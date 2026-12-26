// What the documentation says about threads, with real threads. ThreadSanitizer (a CI job) turns any access that
// these rules do not cover into a failure; without it, the tests still check what the clients see.
#include <atomic>
#include <chrono>
#include <cstdint>
#include <gtest/gtest.h>
#include <mutex>
#include <thread>
#include <vector>
#include "super_modbus/transports.hpp"

using namespace supermb;  // NOLINT(google-build-using-namespace)

namespace {

using Clock = std::chrono::steady_clock;

int64_t MsSince(Clock::time_point start) {
  return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count();
}

/**
 * @brief How long a test waits for another thread to get somewhere before it calls that a failure.
 *
 * No test here passes or fails by how fast threads are: where one has to see that another thread got on, it waits
 * until it has, and this is only the limit for when something is really wrong. A machine that runs every test at
 * once under ThreadSanitizer gives a thread a few milliseconds now and then.
 */
constexpr int64_t kPatienceMs = 30000;

/** @brief Wait until `done` says so. False if it did not within kPatienceMs. */
template <typename Done>
bool Until(Done done) {
  const auto start = Clock::now();
  while (!done()) {
    if (MsSince(start) > kPatienceMs) {
      return false;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));  // and not in the way of the thread waited for
  }
  return true;
}

/**
 * @brief Wait until a thread that calls Poll() without a time limit has got as far as `done` says.
 *
 * If it has not within kPatienceMs, a client connects to `port`, which ends the wait of a server that was not
 * woken: the test then fails instead of standing still.
 */
template <typename Done>
bool WokenUntil(uint16_t port, Done done) {
  const auto start = Clock::now();
  while (!done()) {
    if (MsSince(start) > kPatienceMs) {
      const TcpTransport unstick = TcpTransport::Connect("127.0.0.1", port, 5000);
      return false;
    }
    std::this_thread::yield();
  }
  return true;
}

/** @brief A device and the master that talks to it, each in a thread of its own, over a connection of their own. */
template <typename MasterT, typename SlaveT>
void Converse(uint16_t exchanges, std::atomic<int> &failures) {
  TcpListener listener("127.0.0.1", 0);
  if (!listener.IsOpen()) {
    ++failures;
    return;
  }
  std::thread device([&listener] {
    SlaveT slave(1);
    slave.AddHoldingRegisters({0, 100});
    slave.AddCoils({0, 64});
    TcpTransport connection = listener.Accept(20000);
    while (connection.IsOpen()) {
      (void)slave.Poll(connection, kWaitForever);  // until the master hangs up
    }
  });

  {
    TcpTransport transport = TcpTransport::Connect("127.0.0.1", listener.Port(), 5000);
    MasterT master(transport);
    master.SetTimeout(10000);
    std::vector<uint16_t> values(100);
    for (uint16_t i = 0; i < exchanges; ++i) {
      for (size_t j = 0; j < values.size(); ++j) {
        values[j] = static_cast<uint16_t>(i * 131 + j);
      }
      const bool on = i % 2 == 0;
      if (!master.WriteMultipleRegisters(1, 0, values) || master.ReadHoldingRegisters(1, 0, 100) != values ||
          !master.WriteSingleCoil(1, i % 64, on) || master.ReadCoils(1, i % 64, 1) != std::vector<bool>{on}) {
        ++failures;
        break;
      }
    }
  }  // the master hangs up here
  device.join();
}

}  // namespace

// "Objects of their own in different threads share nothing": no table that is filled on first use, no shared buffer.
TEST(Threads, MastersAndSlavesOfTheirOwnShareNothing) {
  std::atomic<int> failures{0};
  std::vector<std::thread> pairs;
  for (int i = 0; i < 2; ++i) {
    pairs.emplace_back([&failures] { Converse<RtuMaster, RtuSlave>(150, failures); });
    pairs.emplace_back([&failures] { Converse<AsciiMaster, AsciiSlave>(150, failures); });
    pairs.emplace_back([&failures] { Converse<TcpMaster, TcpSlave>(150, failures); });
  }
  for (std::thread &pair : pairs) {
    pair.join();
  }
  EXPECT_EQ(failures, 0);
}

// The same for the core: clients and sessions of their own, exchanging frames through buffers of their own
TEST(Threads, CoreClientsAndServersOfTheirOwnShareNothing) {
  std::atomic<int> failures{0};
  std::vector<std::thread> threads;
  for (int thread = 0; thread < 4; ++thread) {
    threads.emplace_back([&failures, thread] {
      RegisterBank bank(1);
      bank.HoldingRegisters().AddAddressSpan({0, 50});
      core::ServerSession<core::RtuFraming> rtu(bank, 1);
      core::ServerSession<core::AsciiFraming> ascii(bank, 1);
      uint8_t request[core::AsciiFraming::kMaxAduSize];
      uint8_t reply[core::AsciiFraming::kMaxAduSize];
      for (uint16_t i = 0; i < 2000; ++i) {
        const auto value = static_cast<uint16_t>(thread * 10000 + i);
        const uint8_t write_pdu[] = {0x06, 0x00, static_cast<uint8_t>(i % 50), static_cast<uint8_t>(value >> 8),
                                     static_cast<uint8_t>(value & 0xFF)};
        const uint8_t read_pdu[] = {0x03, 0x00, static_cast<uint8_t>(i % 50), 0x00, 0x01};
        // Write with one framing and read with the other, so that every thread computes CRCs and LRCs
        size_t size = core::AsciiFraming::Encode(core::Adu(1, 0, write_pdu), request);
        core::ByteView received(request, size);
        if (ascii.Process(received, reply) != size) {  // the answer to a write is its echo
          ++failures;
          return;
        }
        size = core::RtuFraming::Encode(core::Adu(1, 0, read_pdu), request);
        received = core::ByteView(request, size);
        if (rtu.Process(received, reply) != 7 || reply[3] != static_cast<uint8_t>(value >> 8) ||
            reply[4] != (value & 0xFF)) {
          ++failures;
          return;
        }
      }
    });
  }
  for (std::thread &thread : threads) {
    thread.join();
  }
  EXPECT_EQ(failures, 0);
}

// "If one thread serves a slave while others update its values, give the slave a mutex and hold it around your own
// access": the updates get through without waiting for the serving thread, and a client never sees half of one.
TEST(Threads, ASlaveWithAMutexIsUpdatedByOtherThreadsWhileItIsServed) {
  TcpListener listener("127.0.0.1", 0);
  ASSERT_TRUE(listener.IsOpen());
  TcpSlave slave(1);
  slave.AddInputRegisters({0, 2});
  slave.AddHoldingRegisters({0, 4});
  (void)slave.SetInputRegister(1, 0xFFFF);  // the pair is whole before the first update too
  std::mutex mutex;
  slave.SetMutex(mutex);

  std::atomic<bool> stop{false};
  std::thread serving([&] {
    TcpTransport connection = listener.Accept(20000);
    while (connection.IsOpen()) {
      (void)slave.Poll(connection, kWaitForever);  // waits without the mutex, until the master hangs up
    }
  });
  // Two values that belong together, changed under one lock
  std::atomic<uint32_t> updates{0};
  std::thread updating([&] {
    for (uint16_t n = 1; !stop; ++n) {
      {
        const std::lock_guard<std::mutex> lock(mutex);
        (void)slave.SetInputRegister(0, n);
        (void)slave.SetInputRegister(1, static_cast<uint16_t>(~n));
      }
      ++updates;
      std::this_thread::yield();
    }
  });
  // And a thread that reads back what clients have written
  std::atomic<uint32_t> written_seen{0};
  std::thread reading([&] {
    bool last = false;
    while (!last) {
      last = stop;  // once more after the last request, to see what it wrote
      {
        const std::lock_guard<std::mutex> lock(mutex);
        written_seen = slave.GetHoldingRegister(0).value_or(0);
      }
      std::this_thread::yield();
    }
  });

  uint16_t written = 0;
  {
    TcpTransport transport = TcpTransport::Connect("127.0.0.1", listener.Port(), 5000);
    TcpMaster master(transport);
    master.SetTimeout(10000);
    // One exchange, after which the serving thread is known to wait for the next request, with no time limit.
    // That wait is not under the lock: while the master asks nothing, the other threads take the mutex as often as
    // they like. Were it under the lock, they would never get it, because nothing ends the wait.
    bool answered = master.ReadInputRegisters(1, 0, 2).has_value();
    const uint32_t idle_from = updates;
    EXPECT_TRUE(Until([&] { return updates >= idle_from + 100; }))
        << "the values could not be updated while the slave waited for a request";

    // Then requests and updates at once: 500 exchanges, and as many more as it takes until 100 updates have come
    // between them, however the machine shares its time out
    const uint32_t busy_from = updates;
    const auto start = Clock::now();
    uint16_t exchanges = 0;
    bool whole = true;
    while (whole && answered && (exchanges < 500 || (updates < busy_from + 100 && MsSince(start) < kPatienceMs))) {
      const auto pair = master.ReadInputRegisters(1, 0, 2);
      answered = pair && master.WriteSingleRegister(1, 0, ++exchanges);
      whole = !pair || (*pair)[1] == static_cast<uint16_t>(~(*pair)[0]);
    }
    EXPECT_TRUE(answered);
    EXPECT_TRUE(whole) << "half of an update was served";
    EXPECT_GE(updates, busy_from + 100) << "the values could not be updated while requests were served";
    written = exchanges;
  }  // the master hangs up, which ends the serving thread: whatever went wrong above, no thread is left waiting
  serving.join();
  stop = true;
  updating.join();
  reading.join();
  EXPECT_EQ(slave.GetHoldingRegister(0), written);
  EXPECT_EQ(written_seen, written);
}

// The same slave behind a TcpServer: Poll() waits for all clients without the mutex
TEST(Threads, ATcpServerServesASlaveThatOtherThreadsUpdate) {
  TcpSlave slave(1);
  slave.AddInputRegisters({0, 2});
  (void)slave.SetInputRegister(1, 0xFFFF);  // the pair is whole before the first update too
  std::mutex mutex;
  slave.SetMutex(mutex);
  TcpServer server(slave);
  ASSERT_TRUE(server.Listen("127.0.0.1", 0));
  const uint16_t port = server.Port();

  std::atomic<bool> stop{false};
  std::atomic<bool> ended{false};
  std::thread serving([&] {
    while (!stop) {
      (void)server.Poll(kWaitForever);
    }
    ended = true;
  });
  std::atomic<uint32_t> updates{0};
  std::thread updating([&] {
    for (uint16_t n = 1; !stop; ++n) {
      {
        const std::lock_guard<std::mutex> lock(mutex);
        (void)slave.SetInputRegister(0, n);
        (void)slave.SetInputRegister(1, static_cast<uint16_t>(~n));
      }
      ++updates;
      std::this_thread::yield();
    }
  });

  std::atomic<int> failures{0};
  std::atomic<uint32_t> reads{0};
  uint32_t updates_wanted = 0;
  {
    // One client that stays connected and asks once: after its reply the server is known to wait for its clients,
    // with no time limit. That wait is not under the lock: while nobody asks, the values are updated as often as
    // the other thread likes. Were it under the lock, they would never be, because nothing ends the wait.
    TcpTransport quiet_transport = TcpTransport::Connect("127.0.0.1", port, 5000);
    TcpMaster quiet(quiet_transport);
    quiet.SetTimeout(10000);
    EXPECT_TRUE(quiet.ReadInputRegisters(1, 0, 2).has_value());
    const uint32_t idle_from = updates;
    EXPECT_TRUE(Until([&] { return updates >= idle_from + 100; }))
        << "the values could not be updated while the server waited for its clients";

    // Then four clients at once: 300 reads each, and as many more as it takes until 100 updates have come between
    // them, however the machine shares its time out
    const uint32_t busy_from = updates;
    std::vector<std::thread> clients;
    for (int i = 0; i < 4; ++i) {
      clients.emplace_back([&] {
        TcpTransport transport = TcpTransport::Connect("127.0.0.1", port, 5000);
        TcpMaster master(transport);
        master.SetTimeout(10000);
        const auto start = Clock::now();
        for (int exchange = 0; exchange < 300 || (updates < busy_from + 100 && MsSince(start) < kPatienceMs);
             ++exchange) {
          const auto pair = master.ReadInputRegisters(1, 0, 2);
          if (!pair || (*pair)[1] != static_cast<uint16_t>(~(*pair)[0])) {
            ++failures;
            return;
          }
          ++reads;
        }
      });
    }
    for (std::thread &client : clients) {
      client.join();
    }
    updates_wanted = busy_from + 100;
  }
  stop = true;
  // The server waits without a time limit: this is what ends it
  EXPECT_TRUE(server.Wake());
  const bool woken = WokenUntil(port, [&ended] { return ended.load(); });
  serving.join();
  updating.join();
  EXPECT_TRUE(woken);
  EXPECT_EQ(failures, 0);
  EXPECT_GE(reads, 1200U);
  EXPECT_GE(updates, updates_wanted) << "the values could not be updated while requests were served";
}

// "Any thread may call Wake()": while the server serves, waits without a time limit, and is stopped by a wake-up
TEST(Threads, ATcpServerIsWokenByOtherThreadsWhileItServes) {
  TcpSlave slave(1);
  slave.AddHoldingRegisters({0, 4});
  TcpServer server(slave);
  ASSERT_TRUE(server.Listen("127.0.0.1", 0));
  const uint16_t port = server.Port();

  std::atomic<bool> stop{false};
  std::atomic<bool> ended{false};
  std::atomic<uint32_t> returns{0};
  std::thread serving([&] {
    while (!stop) {
      (void)server.Poll(kWaitForever);
      ++returns;
    }
    ended = true;
  });
  std::atomic<uint32_t> wakes{0};
  std::atomic<int> failures{0};
  std::vector<std::thread> wakers;
  for (int i = 0; i < 3; ++i) {
    wakers.emplace_back([&] {
      while (!stop) {
        if (!server.Wake()) {
          ++failures;
        }
        ++wakes;
        std::this_thread::yield();
      }
    });
  }
  {
    TcpTransport transport = TcpTransport::Connect("127.0.0.1", port, 5000);
    TcpMaster master(transport);
    master.SetTimeout(10000);
    const auto start = Clock::now();
    // 300 exchanges, and as many more as it takes until the other threads have woken the server 100 times
    for (uint16_t exchange = 1; exchange <= 300 || (wakes < 100 && MsSince(start) < kPatienceMs); ++exchange) {
      if (!master.WriteSingleRegister(1, 0, exchange) ||
          master.ReadHoldingRegisters(1, 0, 1) != std::vector<uint16_t>{exchange}) {
        ++failures;
        break;
      }
    }
  }
  stop = true;
  for (std::thread &waker : wakers) {
    waker.join();
  }
  // The server waits without a time limit: this is what ends it
  EXPECT_TRUE(server.Wake());
  const bool woken = WokenUntil(port, [&ended] { return ended.load(); });
  serving.join();
  EXPECT_TRUE(woken);
  EXPECT_EQ(failures, 0);
  EXPECT_GE(wakes, 100U);
  EXPECT_GT(returns, 0U);
}

// No Wake() is lost, however it falls between those of other threads and the server taking note of them: after
// each burst from several threads, one more call still ends a wait without a time limit
TEST(Threads, AWakeAfterManyFromOtherThreadsStillEndsTheWait) {
  TcpSlave slave(1);
  TcpServer server(slave);
  ASSERT_TRUE(server.Listen("127.0.0.1", 0));
  const uint16_t port = server.Port();

  std::atomic<bool> stop{false};
  std::atomic<bool> ended{false};
  std::atomic<uint32_t> returns{0};
  std::thread serving([&] {
    while (!stop) {
      (void)server.Poll(kWaitForever);
      ++returns;
    }
    ended = true;
  });
  int lost = 0;
  for (int round = 0; round < 200 && lost == 0; ++round) {
    std::vector<std::thread> wakers;
    for (int i = 0; i < 3; ++i) {
      wakers.emplace_back([&server] {
        for (int call = 0; call < 50; ++call) {
          (void)server.Wake();
        }
      });
    }
    for (std::thread &waker : wakers) {
      waker.join();
    }
    // What the burst left behind is taken by a return or two; then the server waits again
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
    const uint32_t before = returns;
    EXPECT_TRUE(server.Wake());
    if (!WokenUntil(port, [&returns, before] { return returns != before; })) {
      ++lost;
    }
  }
  stop = true;
  (void)server.Wake();
  const bool woken = WokenUntil(port, [&ended] { return ended.load(); });
  serving.join();
  EXPECT_EQ(lost, 0);
  EXPECT_TRUE(woken);
}

// Wake() from other threads while the server is closed and listens again: a call finds the server listening or
// closed, never a socket that is no longer the server's
TEST(Threads, ATcpServerIsClosedAndReopenedWhileOtherThreadsWakeIt) {
  TcpSlave slave(1);
  TcpServer server(slave);
  std::atomic<bool> stop{false};
  std::atomic<uint32_t> woken{0};
  std::atomic<uint32_t> refused{0};
  std::vector<std::thread> wakers;
  for (int i = 0; i < 3; ++i) {
    wakers.emplace_back([&] {
      while (!stop) {
        ++(server.Wake() ? woken : refused);
        std::this_thread::yield();
      }
    });
  }
  int failures = 0;
  // 200 times, and as many more as it takes until a call from another thread has found the server listening
  const auto start = Clock::now();
  for (int round = 0; round < 200 || (woken == 0 && MsSince(start) < kPatienceMs); ++round) {
    if (!server.Listen("127.0.0.1", 0)) {
      ++failures;
      break;
    }
    // A client of our own, so that sockets are opened and closed around the one the wakers use
    const TcpTransport client = TcpTransport::Connect("127.0.0.1", server.Port(), 5000);
    if (!client.IsOpen() || server.Poll(1) < 0) {
      ++failures;
    }
    server.Close();
  }
  stop = true;
  for (std::thread &waker : wakers) {
    waker.join();
  }
  EXPECT_EQ(failures, 0);
  EXPECT_GT(woken, 0U);
  EXPECT_FALSE(server.Wake());
}
