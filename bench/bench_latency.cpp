/**
 * @file bench_latency.cpp
 * @brief How long a request takes to come back with its response
 *
 * Four measurements, each a read of ten holding registers:
 *
 *   socket echo   the floor: the same bytes there and back over the same socket, with no Modbus involved
 *   TCP           TcpMaster and TcpSlave over that socket, the slave in a second thread
 *   RTU           RtuMaster and RtuSlave over that socket (RTU over a stream)
 *   core          client and server sessions in memory: the processing cost alone, no I/O and no threads
 *
 * What the library adds to a request is the difference between a Modbus row and the echo row.
 *
 * Usage: bench_latency [--iterations N] [--max-overhead-us N]
 *   --max-overhead-us  exit with an error if the median of the TCP or RTU row exceeds the echo median by more
 */

#include <sys/socket.h>
#include <unistd.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <thread>
#include <vector>
#include "super_modbus/core/core.hpp"
#include "super_modbus/rtu/rtu_master.hpp"
#include "super_modbus/rtu/rtu_slave.hpp"
#include "super_modbus/tcp/tcp_master.hpp"
#include "super_modbus/tcp/tcp_slave.hpp"
#include "tcp_transport.hpp"

namespace {

using Clock = std::chrono::steady_clock;

constexpr uint16_t kRegisters = 10;
constexpr size_t kTcpRequestSize = 12;                   // MBAP header + read request
constexpr size_t kTcpResponseSize = 9 + 2 * kRegisters;  // MBAP header + byte count + registers

struct Result {
  std::string name;
  double median_us;
  double p99_us;
  double max_us;
};

/** @brief Run `request` `iterations` times, after a short warm-up, and summarise how long each call took. */
Result Measure(const std::string &name, int iterations, const std::function<bool()> &request) {
  for (int i = 0; i < 20; ++i) {
    if (!request()) {
      std::fprintf(stderr, "%s: request failed during warm-up\n", name.c_str());
      std::exit(1);
    }
  }
  std::vector<double> samples;
  samples.reserve(static_cast<size_t>(iterations));
  for (int i = 0; i < iterations; ++i) {
    const auto start = Clock::now();
    if (!request()) {
      std::fprintf(stderr, "%s: request %d failed\n", name.c_str(), i);
      std::exit(1);
    }
    samples.push_back(std::chrono::duration<double, std::micro>(Clock::now() - start).count());
  }
  std::sort(samples.begin(), samples.end());
  return {name, samples[samples.size() / 2], samples[samples.size() * 99 / 100], samples.back()};
}

/** @brief Two connected stream sockets. */
struct SocketPair {
  SocketPair() {
    if (::socketpair(AF_UNIX, SOCK_STREAM, 0, fds) != 0) {
      std::perror("socketpair");
      std::exit(1);
    }
  }
  int fds[2]{-1, -1};
};

bool ReadAll(int fd, uint8_t *data, size_t size) {
  size_t done = 0;
  while (done < size) {
    const ssize_t n = ::read(fd, data + done, size - done);
    if (n <= 0) {
      return false;
    }
    done += static_cast<size_t>(n);
  }
  return true;
}

Result Echo(int iterations) {
  SocketPair sockets;
  std::thread peer([fd = sockets.fds[1]] {
    uint8_t request[kTcpRequestSize];
    const uint8_t response[kTcpResponseSize]{};
    while (ReadAll(fd, request, sizeof(request))) {
      if (::write(fd, response, sizeof(response)) != static_cast<ssize_t>(sizeof(response))) {
        break;
      }
    }
  });
  const Result result = Measure("socket echo", iterations, [fd = sockets.fds[0]] {
    const uint8_t request[kTcpRequestSize]{};
    uint8_t response[kTcpResponseSize];
    return ::write(fd, request, sizeof(request)) == static_cast<ssize_t>(sizeof(request)) &&
           ReadAll(fd, response, sizeof(response));
  });
  ::close(sockets.fds[0]);
  peer.join();
  ::close(sockets.fds[1]);
  return result;
}

template <typename Master, typename Slave>
Result Blocking(const std::string &name, int iterations) {
  SocketPair sockets;
  std::atomic<bool> stop{false};
  std::thread device([fd = sockets.fds[1], &stop] {
    supermb::TcpConnectionTransport transport(fd);
    Slave slave(1);
    slave.AddHoldingRegisters({0, 100});
    while (!stop) {
      (void)slave.ProcessIncomingFrame(transport, 50);
    }
  });
  Result result;
  {
    supermb::TcpConnectionTransport transport(sockets.fds[0]);
    Master master(transport);
    result = Measure(name, iterations, [&master] {
      const auto registers = master.ReadHoldingRegisters(1, 0, kRegisters);
      return registers.has_value() && registers->size() == kRegisters;
    });
    stop = true;
    ::shutdown(sockets.fds[0], SHUT_RDWR);  // wakes the device if it is waiting in a read
    device.join();
  }
  return result;
}

Result Core(int iterations) {
  using namespace supermb;        // NOLINT(google-build-using-namespace)
  using namespace supermb::core;  // NOLINT(google-build-using-namespace)

  class Model final : public DataModel {
   public:
    ExceptionCode ReadHoldingRegisters(uint16_t address, MutableRegisterView out) override {
      for (uint16_t i = 0; i < out.size(); ++i) {
        out.Set(i, static_cast<uint16_t>(address + i));
      }
      return ExceptionCode::kNone;
    }
  };
  static Model model;
  static ServerSession<MbapFraming> server(model, 1);
  static ClientSession<MbapFraming> client;
  static uint16_t transaction_id = 0;
  static volatile unsigned sink = 0;

  // One sample is a thousand requests: a single one is too short for the clock
  constexpr int kBatch = 1000;
  Result result = Measure("core (in memory)", std::max(iterations / 10, 100), [] {
    for (int i = 0; i < kBatch; ++i) {
      uint8_t pdu[kMaxPduSize];
      uint8_t wire[MbapFraming::kMaxAduSize];
      uint8_t reply[MbapFraming::kMaxAduSize];
      const size_t pdu_size = BuildReadRequest(FunctionCode::kReadHR, 0, kRegisters, ByteOrder::BigEndian, pdu);
      const size_t size = client.Begin(Adu(1, ++transaction_id, ByteView(pdu, pdu_size)), wire, 0, 1000);
      ByteView request(wire, size);
      const size_t reply_size = server.Process(request, reply);
      ByteView response(reply, reply_size);
      RegisterView registers;
      if (client.Poll(response, 0) != Status::kOk ||
          ParseRegisters(client.Response(), kRegisters, ByteOrder::BigEndian, registers) != Status::kOk) {
        return false;
      }
      sink = sink + registers[kRegisters - 1];
    }
    return true;
  });
  result.median_us /= kBatch;
  result.p99_us /= kBatch;
  result.max_us /= kBatch;
  (void)sink;
  return result;
}

}  // namespace

int main(int argc, char *argv[]) {
  int iterations = 2000;
  double max_overhead_us = -1;
  for (int i = 1; i + 1 < argc; i += 2) {
    if (std::strcmp(argv[i], "--iterations") == 0) {
      iterations = std::atoi(argv[i + 1]);
    } else if (std::strcmp(argv[i], "--max-overhead-us") == 0) {
      max_overhead_us = std::atof(argv[i + 1]);
    }
  }
  if (iterations < 100) {
    std::fprintf(stderr, "usage: %s [--iterations N (at least 100)] [--max-overhead-us N]\n", argv[0]);
    return 2;
  }

  const Result echo = Echo(iterations);
  const std::vector<Result> results{
      echo,
      Blocking<supermb::TcpMaster, supermb::TcpSlave>("TCP master and slave", iterations),
      Blocking<supermb::RtuMaster, supermb::RtuSlave>("RTU master and slave", iterations),
      Core(iterations),
  };

  std::printf("Read of %d holding registers, request to response, in microseconds (%d requests each)\n\n", kRegisters,
              iterations);
  std::printf("| Measurement | Median | 99th percentile | Maximum | Median over echo |\n");
  std::printf("|---|---:|---:|---:|---:|\n");
  bool ok = true;
  for (const Result &result : results) {
    const bool is_io = &result != &results.back();
    const double overhead = result.median_us - echo.median_us;
    std::printf("| %s | %.2f | %.2f | %.2f | ", result.name.c_str(), result.median_us, result.p99_us, result.max_us);
    if (!is_io || &result == &results.front()) {
      std::printf("- |\n");
    } else {
      std::printf("%.2f |\n", overhead);
      if (max_overhead_us >= 0 && overhead > max_overhead_us) {
        std::fprintf(stderr, "%s: median is %.2f us over the echo; the limit is %.2f us\n", result.name.c_str(),
                     overhead, max_overhead_us);
        ok = false;
      }
    }
  }
  return ok ? 0 : 1;
}
