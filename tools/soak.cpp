/**
 * @file soak.cpp
 * @brief Runs the library under load for a long time and checks that nothing goes wrong or grows
 *
 *   ./soak [seconds] [clients]        (defaults: 10 seconds, 8 clients)
 *
 * Everything runs in this one process, over TCP on this machine:
 *
 *   - a TcpServer that serves a slave whose values another thread keeps updating
 *   - `clients` masters that each write their own registers, read them back and compare, and that hang up and
 *     connect again every so often
 *   - a client that misbehaves in turn: connects and leaves, sends something that is not Modbus, sends half a
 *     request, does not read its reply, sends ten requests at once, asks for a unit that is not there
 *   - an RTU master whose device closes the connection four times a second, as a restarting device does, and which
 *     is to recover by itself
 *
 * It fails (exit code 1) if a master reads a value it did not write, if a request fails that had no reason to, if
 * the server's counters do not add up, or if at the end the process holds more open descriptors than at the start
 * or clearly more memory than after a quarter of the run (Linux; memory is not compared under a sanitizer, which
 * has its own check for leaks).
 *
 * CI runs it for a short while on every change, also under the sanitizers, and for much longer once a week
 * (.github/workflows/soak.yml).
 */

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "super_modbus/transports.hpp"

#ifdef __linux__
#include <dirent.h>
#include <unistd.h>
#endif

#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define SOAK_UNDER_SANITIZER 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) || __has_feature(memory_sanitizer)
#define SOAK_UNDER_SANITIZER 1
#endif
#endif

namespace {

using Clock = std::chrono::steady_clock;
using supermb::TcpTransport;

constexpr uint16_t kRegistersPerClient = 8;
constexpr uint32_t kRequestTimeoutMs = 10000;  // generous: a request that takes this long has been lost
constexpr int64_t kDeviceLifeMs = 250;

std::atomic<bool> g_stop{false};

/** @brief What the threads count; `problems` is what must stay 0. */
struct Tally {
  std::atomic<uint64_t> requests{0};       // by the well-behaved masters
  std::atomic<uint64_t> reconnects{0};     // times such a master hung up and connected again
  std::atomic<uint64_t> misbehaviours{0};  // connections of the client that misbehaves
  std::atomic<uint64_t> rtu_requests{0};   // by the RTU master
  std::atomic<uint64_t> rtu_lost{0};       // of those, failed because the device had just restarted
  std::atomic<uint64_t> device_restarts{0};
  std::atomic<uint64_t> problems{0};
};

void Problem(Tally &tally, const char *what) {
  if (tally.problems++ < 20) {
    (void)std::fprintf(stderr, "PROBLEM: %s\n", what);
  }
}

int64_t MsSince(Clock::time_point start) {
  return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count();
}

/** @brief A master that owns eight registers of the server: what it reads must be what it wrote last. */
void WellBehaved(uint16_t port, uint16_t index, Tally &tally) {
  TcpTransport transport = TcpTransport::Connect("127.0.0.1", port, 5000);
  if (!transport.IsOpen()) {
    Problem(tally, "a master could not connect");
    return;
  }
  supermb::TcpMaster master(transport);
  master.SetTimeout(kRequestTimeoutMs);
  const auto base = static_cast<uint16_t>(index * kRegistersPerClient);
  std::vector<uint16_t> values(kRegistersPerClient);
  for (uint32_t round = 1; !g_stop; ++round) {
    for (size_t i = 0; i < values.size(); ++i) {
      values[i] = static_cast<uint16_t>(round * 31 + index * 1009 + i);
    }
    if (!master.WriteMultipleRegisters(1, base, values)) {
      Problem(tally, "a write failed");
    } else if (master.ReadHoldingRegisters(1, base, kRegistersPerClient) != values) {
      Problem(tally, "a master read something other than it wrote");
    }
    // Two values that the updating thread changes together
    const auto pair = master.ReadInputRegisters(1, 0, 2);
    if (!pair || (*pair)[1] != static_cast<uint16_t>(~(*pair)[0])) {
      Problem(tally, "a master saw half of an update, or none");
    }
    // A request the server has to refuse
    if (master.ReadHoldingRegisters(1, 60000, 1).exception() != supermb::ExceptionCode::kIllegalDataAddress) {
      Problem(tally, "an unmapped address was not refused");
    }
    tally.requests += 4;
    if (round % 2000 == 0) {
      if (!transport.Reconnect()) {
        Problem(tally, "a master could not connect again");
        return;
      }
      ++tally.reconnects;
    }
  }
}

/** @brief One connection of a client that does not behave; none of it may disturb the others. */
void Misbehave(uint16_t port, uint32_t scenario, Tally &tally) {
  TcpTransport transport = TcpTransport::Connect("127.0.0.1", port, 5000);
  if (!transport.IsOpen()) {
    Problem(tally, "the misbehaving client could not connect");
    return;
  }
  // Read holding registers 0 and 1 of unit 1, as transaction 7
  const uint8_t request[] = {0x00, 0x07, 0x00, 0x00, 0x00, 0x06, 0x01, 0x03, 0x00, 0x00, 0x00, 0x02};
  uint8_t buffer[256];
  switch (scenario % 6) {
    case 0:  // connects and leaves
      break;
    case 1: {  // not Modbus: the server is to hang up
      static const char text[] = "GET / HTTP/1.1\r\n\r\n";
      // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): text as bytes
      (void)transport.Write(supermb::core::ByteView(reinterpret_cast<const uint8_t *>(text), sizeof(text) - 1));
      if (transport.Read(buffer, 5000) >= 0) {
        Problem(tally, "a client that does not speak Modbus was not disconnected");
      }
      break;
    }
    case 2:  // half a request, then gone
      (void)transport.Write(supermb::core::ByteView(request, 5));
      break;
    case 3:  // a request whose reply it never reads
      (void)transport.Write(request);
      break;
    case 4: {  // ten requests in one piece: ten replies, in order
      uint8_t many[10 * sizeof(request)];
      for (size_t i = 0; i < 10; ++i) {
        std::copy(std::begin(request), std::end(request), many + i * sizeof(request));
        many[i * sizeof(request) + 1] = static_cast<uint8_t>(i);
      }
      (void)transport.Write(many);
      size_t received = 0;
      const auto start = Clock::now();
      while (received < 10 * 13 && MsSince(start) < kRequestTimeoutMs) {
        const int count = transport.Read(supermb::core::ByteSpan(buffer + received, sizeof(buffer) - received), 1000);
        if (count < 0) {
          break;
        }
        received += static_cast<size_t>(count);
      }
      bool in_order = received == 10 * 13;
      for (size_t i = 0; in_order && i < 10; ++i) {
        in_order = buffer[i * 13 + 1] == i && buffer[i * 13 + 7] == 0x03;
      }
      if (!in_order) {
        Problem(tally, "ten requests sent at once did not get ten replies in order");
      }
      break;
    }
    default: {  // a unit that is not there: no answer, and the connection stays
      uint8_t other[sizeof(request)];
      std::copy(std::begin(request), std::end(request), other);
      other[6] = 9;
      (void)transport.Write(other);
      if (transport.Read(buffer, 20) != 0) {
        Problem(tally, "a request for another unit was answered, or the client disconnected");
      }
      break;
    }
  }
  ++tally.misbehaviours;
}

/** @brief An RTU device (here reached over TCP) that restarts four times a second. */
void RestartingDevice(supermb::TcpListener &listener, Tally &tally) {
  supermb::RtuSlave slave(1);
  slave.AddHoldingRegisters({0, 16});
  while (!g_stop) {
    TcpTransport connection = listener.Accept(100);
    const auto born = Clock::now();
    while (connection.IsOpen() && MsSince(born) < kDeviceLifeMs && !g_stop) {
      (void)slave.Poll(connection, 50);
    }
    if (connection.IsOpen() && !g_stop) {
      ++tally.device_restarts;
    }
  }  // closing the connection is the restart
}

/** @brief The master of that device: it loses a request when the device restarts, and then carries on. */
void RtuMasterOfRestartingDevice(uint16_t port, Tally &tally) {
  TcpTransport transport = TcpTransport::Connect("127.0.0.1", port, 5000);
  transport.SetAutoReconnect(true, 0);
  supermb::RtuMaster master(transport);
  master.SetTimeout(kRequestTimeoutMs);
  bool lost_last = false;
  for (uint16_t round = 1; !g_stop; ++round) {
    const bool ok =
        master.WriteSingleRegister(1, 3, round) && master.ReadHoldingRegisters(1, 3, 1) == std::vector<uint16_t>{round};
    ++tally.rtu_requests;
    if (!ok) {
      ++tally.rtu_lost;
      if (lost_last && !g_stop) {
        Problem(tally, "the RTU master did not recover after its device restarted");
      }
    }
    lost_last = !ok;
  }
}

struct Resources {
  long open_descriptors{-1};
  long resident_kb{-1};
};

Resources Measure() {
  Resources resources;
#ifdef __linux__
  if (DIR *directory = opendir("/proc/self/fd")) {
    long count = 0;
    while (readdir(directory) != nullptr) {  // NOLINT(concurrency-mt-unsafe): the only thread that lists it
      ++count;
    }
    (void)closedir(directory);
    resources.open_descriptors = count - 3;  // ".", ".." and the descriptor of the listing itself
  }
  if (std::FILE *statm = std::fopen("/proc/self/statm", "r")) {
    long total = 0;
    long resident = 0;
    if (std::fscanf(statm, "%ld %ld", &total, &resident) == 2) {
      resources.resident_kb = resident * (sysconf(_SC_PAGESIZE) / 1024);
    }
    (void)std::fclose(statm);
  }
#endif
  return resources;
}

}  // namespace

int main(int argc, const char *argv[]) {
  const long seconds = argc > 1 ? std::atol(argv[1]) : 10;
  const long clients = argc > 2 ? std::atol(argv[2]) : 8;
  if (seconds < 1 || clients < 1 || clients > 200) {
    (void)std::fprintf(stderr, "usage: %s [seconds] [clients, at most 200]\n", argv[0]);
    return 2;
  }
  Tally tally;
  const Resources at_start = Measure();

  // The server, its values, and the mutex that lets another thread update them
  supermb::TcpSlave slave(1);
  slave.AddHoldingRegisters({0, static_cast<uint16_t>(clients * kRegistersPerClient)});
  slave.AddInputRegisters({0, 2});
  (void)slave.SetInputRegister(1, 0xFFFF);
  std::mutex mutex;
  slave.SetMutex(mutex);
  supermb::TcpServer server(slave);
  server.SetMaxClients(static_cast<size_t>(clients) + 32);
  supermb::TcpListener device_listener("127.0.0.1", 0);
  if (!server.Listen("127.0.0.1", 0) || !device_listener.IsOpen()) {
    (void)std::fprintf(stderr, "cannot listen on this machine\n");
    return 2;
  }
  const uint16_t port = server.Port();

  std::atomic<bool> stop_serving{false};
  std::thread serving([&] {
    while (!stop_serving) {
      (void)server.Poll(20);
    }
  });
  std::vector<std::thread> threads;
  threads.emplace_back([&] {  // the application behind the server
    for (uint16_t n = 1; !g_stop; ++n) {
      {
        const std::lock_guard<std::mutex> lock(mutex);
        (void)slave.SetInputRegister(0, n);
        (void)slave.SetInputRegister(1, static_cast<uint16_t>(~n));
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  });
  for (long i = 0; i < clients; ++i) {
    threads.emplace_back(WellBehaved, port, static_cast<uint16_t>(i), std::ref(tally));
  }
  threads.emplace_back([&] {
    for (uint32_t scenario = 0; !g_stop; ++scenario) {
      Misbehave(port, scenario, tally);
      // Paced, so that a long run does not use up the machine's port numbers (a closed connection keeps its own
      // for a minute)
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
  });
  threads.emplace_back(RestartingDevice, std::ref(device_listener), std::ref(tally));
  threads.emplace_back(RtuMasterOfRestartingDevice, device_listener.Port(), std::ref(tally));

  // Watch, and remember what the process held once everything was up and running
  const auto start = Clock::now();
  const int64_t run_ms = seconds * 1000;
  Resources warmed_up;
  int64_t next_report_ms = run_ms / 10;
  while (MsSince(start) < run_ms && tally.problems == 0) {
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    if (warmed_up.resident_kb < 0 && MsSince(start) >= run_ms / 4) {
      warmed_up = Measure();
    }
    if (MsSince(start) >= next_report_ms) {
      next_report_ms += run_ms / 10;
      (void)std::printf("%4lld s: %llu requests, %llu reconnects, %llu misbehaving connections, %llu device restarts\n",
                        static_cast<long long>(MsSince(start) / 1000),
                        static_cast<unsigned long long>(tally.requests + tally.rtu_requests),
                        static_cast<unsigned long long>(tally.reconnects),
                        static_cast<unsigned long long>(tally.misbehaviours),
                        static_cast<unsigned long long>(tally.device_restarts));
      (void)std::fflush(stdout);
    }
  }
  g_stop = true;
  for (std::thread &thread : threads) {
    thread.join();
  }
  // Every client has hung up: the server is to notice and end up with none. (From here on this thread serves:
  // a server belongs to one thread at a time.)
  stop_serving = true;
  serving.join();
  const auto ended = Clock::now();
  while (server.Clients() != 0 && MsSince(ended) < 5000) {
    (void)server.Poll(10);
  }
  device_listener.Close();

  const supermb::core::ServerCounters counters = server.Counters();
  const supermb::TcpServerStats &stats = server.Stats();
  const size_t still_connected = server.Clients();
  server.Close();
  const Resources at_end = Measure();

  if (still_connected != 0) {
    Problem(tally, "the server still has clients after all of them hung up");
  }
  // (the server's counters are 32 bits wide and start again from 0 in a very long run)
  if (tally.requests < UINT32_MAX && counters.requests < tally.requests) {
    Problem(tally, "the server counted fewer requests than the masters got answers");
  }
  if (stats.accepted != stats.closed + stats.not_modbus + stats.idle + stats.displaced + stats.stalled) {
    Problem(tally, "the server's connection statistics do not add up");
  }
  if (stats.not_modbus == 0 || stats.displaced != 0 || stats.idle != 0) {
    Problem(tally, "the server disconnected clients for reasons other than the ones given to it");
  }
  if (tally.requests == 0 || tally.rtu_requests == tally.rtu_lost) {
    Problem(tally, "no requests got through");
  }
  // A restart costs the master the request it was making, and no more
  if (tally.rtu_lost > tally.device_restarts + 1) {
    Problem(tally, "the RTU master lost more requests than its device restarted");
  }
  if (at_start.open_descriptors >= 0 && at_end.open_descriptors > at_start.open_descriptors) {
    Problem(tally, "more descriptors are open than at the start");
  }
#ifndef SOAK_UNDER_SANITIZER
  if (warmed_up.resident_kb > 0 && at_end.resident_kb > warmed_up.resident_kb + warmed_up.resident_kb / 5 + 2048) {
    Problem(tally, "the process holds clearly more memory than after a quarter of the run");
  }
#endif

  (void)std::printf(
      "\n%llu requests by %ld masters (%llu reconnects), %llu connections of a misbehaving client\n"
      "server: %u requests, %u exceptions, %u bad frames; connections: %u accepted, %u closed, %u not Modbus, "
      "%u stalled\n"
      "RTU master: %llu requests, %llu lost to %llu restarts of its device\n"
      "open descriptors: %ld at the start, %ld at the end; memory: %ld kB after a quarter, %ld kB at the end\n"
      "%s\n",
      static_cast<unsigned long long>(tally.requests), clients, static_cast<unsigned long long>(tally.reconnects),
      static_cast<unsigned long long>(tally.misbehaviours), static_cast<unsigned>(counters.requests),
      static_cast<unsigned>(counters.exceptions), static_cast<unsigned>(counters.bad_frames),
      static_cast<unsigned>(stats.accepted), static_cast<unsigned>(stats.closed),
      static_cast<unsigned>(stats.not_modbus), static_cast<unsigned>(stats.stalled),
      static_cast<unsigned long long>(tally.rtu_requests), static_cast<unsigned long long>(tally.rtu_lost),
      static_cast<unsigned long long>(tally.device_restarts), at_start.open_descriptors, at_end.open_descriptors,
      warmed_up.resident_kb, at_end.resident_kb, tally.problems == 0 ? "OK" : "FAILED");
  return tally.problems == 0 ? 0 : 1;
}
