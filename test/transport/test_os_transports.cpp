// The TCP, UDP and serial transports of super-modbus-transports, against the real operating system
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <gtest/gtest.h>
#include <thread>
#include <vector>
#include "super_modbus/super_modbus.hpp"
#include "super_modbus/transport/serial_transport.hpp"
#include "super_modbus/transport/tcp_transport.hpp"
#include "super_modbus/transport/udp_transport.hpp"

#ifndef _WIN32
#include <fcntl.h>
#include <poll.h>
#include <stdlib.h>
#include <unistd.h>
#endif

using namespace supermb;  // NOLINT(google-build-using-namespace)
using core::Status;

namespace {

using Bytes = std::vector<uint8_t>;
using Clock = std::chrono::steady_clock;

int64_t MsSince(Clock::time_point start) {
  return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count();
}

void SleepMs(int ms) {
  std::this_thread::sleep_for(std::chrono::milliseconds(ms));
}

/** @brief Read until `count` bytes have arrived or nothing arrives for a second. */
Bytes ReadExactly(ByteTransport &transport, size_t count) {
  Bytes received;
  std::array<uint8_t, 64> piece{};
  while (received.size() < count) {
    const int n = transport.Read(core::ByteSpan(piece.data(), std::min(piece.size(), count - received.size())), 1000);
    if (n <= 0) {
      break;
    }
    received.insert(received.end(), piece.begin(), piece.begin() + n);
  }
  return received;
}

/** @brief A TCP connection to this machine itself, with both ends. */
struct TcpPair {
  TcpPair()
      : listener("127.0.0.1", 0),
        client(TcpTransport::Connect("127.0.0.1", listener.Port(), 5000)),
        server(listener.Accept(5000)) {}

  TcpListener listener;
  TcpTransport client;
  TcpTransport server;
};

template <typename SlaveT>
void Populate(SlaveT &slave) {
  slave.AddHoldingRegisters({0, 10});
  slave.AddCoils({0, 16});
  for (uint16_t i = 0; i < 10; ++i) {
    slave.SetHoldingRegister(i, static_cast<uint16_t>(100 + i));
  }
}

}  // namespace

// ---------------------------------------------------------------------------------------------------------------------
// TCP
// ---------------------------------------------------------------------------------------------------------------------

TEST(TcpTransport, AClosedTransportFails) {
  TcpTransport transport;
  uint8_t buffer[8];
  EXPECT_FALSE(transport.IsOpen());
  EXPECT_EQ(transport.Handle(), kNoSocket);
  EXPECT_LT(transport.Read(buffer, 0), 0);
  EXPECT_LT(transport.Read(buffer, 1000), 0);
  EXPECT_LT(transport.Write(Bytes{1, 2, 3}), 0);
  transport.Close();  // harmless
}

TEST(TcpTransport, ConnectsAndCarriesBytesBothWays) {
  TcpPair pair;
  ASSERT_TRUE(pair.listener.IsOpen());
  ASSERT_NE(pair.listener.Port(), 0);
  ASSERT_TRUE(pair.client.IsOpen());
  ASSERT_TRUE(pair.server.IsOpen());
  EXPECT_NE(pair.client.Handle(), kNoSocket);

  EXPECT_EQ(pair.client.Write(Bytes{1, 2, 3}), 3);
  EXPECT_EQ(ReadExactly(pair.server, 3), (Bytes{1, 2, 3}));
  EXPECT_EQ(pair.server.Write(Bytes{9, 8, 7, 6}), 4);
  EXPECT_EQ(ReadExactly(pair.client, 4), (Bytes{9, 8, 7, 6}));
  EXPECT_TRUE(pair.client.Flush());
}

TEST(TcpTransport, ConnectsByHostName) {
  TcpListener listener("127.0.0.1", 0);
  ASSERT_TRUE(listener.IsOpen());
  TcpTransport client = TcpTransport::Connect("localhost", listener.Port(), 5000);
  if (!client.IsOpen()) {
    GTEST_SKIP() << "\"localhost\" does not lead to 127.0.0.1 on this machine";
  }
  EXPECT_TRUE(listener.Accept(5000).IsOpen());
}

TEST(TcpTransport, ReadDoesNotWaitWhenToldNotTo) {
  TcpPair pair;
  ASSERT_TRUE(pair.server.IsOpen());
  uint8_t buffer[8];
  const auto start = Clock::now();
  EXPECT_EQ(pair.client.Read(buffer, 0), 0);
  EXPECT_LT(MsSince(start), 1000);

  ASSERT_EQ(pair.server.Write(Bytes{1, 2, 3}), 3);
  SleepMs(50);  // across the loopback interface
  EXPECT_EQ(pair.client.Read(buffer, 0), 3);
  EXPECT_EQ(buffer[2], 3);
}

TEST(TcpTransport, ReadGivesUpWhenTheTimeIsOver) {
  TcpPair pair;
  ASSERT_TRUE(pair.server.IsOpen());
  uint8_t buffer[8];
  const auto start = Clock::now();
  EXPECT_EQ(pair.client.Read(buffer, 60), 0);
  EXPECT_GE(MsSince(start), 40);  // timers are coarse on some systems
  EXPECT_LT(MsSince(start), 2000);
  EXPECT_TRUE(pair.client.IsOpen());
}

TEST(TcpTransport, ReadIsWokenByTheBytesItWaitsFor) {
  TcpPair pair;
  ASSERT_TRUE(pair.server.IsOpen());
  std::thread sender([&pair] {
    SleepMs(30);
    EXPECT_EQ(pair.server.Write(Bytes{9, 8}), 2);
  });
  uint8_t buffer[8];
  const auto start = Clock::now();
  EXPECT_EQ(pair.client.Read(buffer, 10000), 2);  // returns what is there; does not wait for the buffer to fill
  EXPECT_LT(MsSince(start), 5000);
  sender.join();

  std::thread late_sender([&pair] {
    SleepMs(30);
    EXPECT_EQ(pair.server.Write(Bytes{7}), 1);
  });
  EXPECT_EQ(pair.client.Read(buffer, kWaitForever), 1);
  EXPECT_EQ(buffer[0], 7);
  late_sender.join();
}

TEST(TcpTransport, HandsOutWhatArrivedInTheSizesAsked) {
  TcpPair pair;
  ASSERT_TRUE(pair.server.IsOpen());
  ASSERT_EQ(pair.server.Write(Bytes{0, 1, 2, 3, 4, 5, 6, 7, 8, 9}), 10);
  uint8_t buffer[16];
  EXPECT_EQ(pair.client.Buffered(), 0U);
  ASSERT_EQ(pair.client.Read(core::ByteSpan(buffer, 3), 1000), 3);
  EXPECT_EQ(buffer[2], 2);
  // The rest may have arrived with the first three or after them. Whoever waits on the socket itself has to know
  // which: what the transport already holds does not make the socket readable
  const size_t held = pair.client.Buffered();
  EXPECT_LE(held, 7U);
  if (held > 0) {
    EXPECT_EQ(pair.client.Read(core::ByteSpan(buffer, 2), 0), 2);
    EXPECT_EQ(buffer[1], 4);
    EXPECT_EQ(pair.client.Buffered(), held - 2);
    EXPECT_EQ(ReadExactly(pair.client, 5), (Bytes{5, 6, 7, 8, 9}));
  } else {
    EXPECT_EQ(ReadExactly(pair.client, 7), (Bytes{3, 4, 5, 6, 7, 8, 9}));
  }
  EXPECT_EQ(pair.client.Buffered(), 0U);
  EXPECT_EQ(pair.client.Read(buffer, 0), 0);
}

TEST(TcpTransport, ReadReportsAConnectionClosedByTheOtherSide) {
  TcpPair pair;
  ASSERT_TRUE(pair.server.IsOpen());
  ASSERT_EQ(pair.server.Write(Bytes{5, 6}), 2);
  pair.server.Close();
  EXPECT_FALSE(pair.server.IsOpen());

  // What was sent before the connection was closed still arrives
  EXPECT_EQ(ReadExactly(pair.client, 2), (Bytes{5, 6}));
  uint8_t buffer[8];
  const auto start = Clock::now();
  EXPECT_LT(pair.client.Read(buffer, 10000), 0);
  EXPECT_LT(MsSince(start), 5000);
  EXPECT_FALSE(pair.client.IsOpen());
  EXPECT_LT(pair.client.Read(buffer, 0), 0);
  EXPECT_LT(pair.client.Write(Bytes{1}), 0);
}

TEST(TcpTransport, ConnectFailsWhenNobodyListens) {
  uint16_t port = 0;
  {
    TcpListener listener("127.0.0.1", 0);
    ASSERT_TRUE(listener.IsOpen());
    port = listener.Port();
  }
  const auto start = Clock::now();
  EXPECT_FALSE(TcpTransport::Connect("127.0.0.1", port, 3000).IsOpen());
  EXPECT_LT(MsSince(start), 10000);
  EXPECT_FALSE(TcpTransport::Connect("no such host.invalid", 502, 3000).IsOpen());
}

TEST(TcpTransport, MovingKeepsTheConnection) {
  TcpPair pair;
  ASSERT_TRUE(pair.server.IsOpen());
  ASSERT_EQ(pair.server.Write(Bytes{1, 2, 3, 4}), 4);
  uint8_t buffer[8];
  ASSERT_EQ(pair.client.Read(core::ByteSpan(buffer, 1), 1000), 1);

  TcpTransport moved(std::move(pair.client));
  EXPECT_TRUE(moved.IsOpen());
  EXPECT_FALSE(pair.client.IsOpen());  // NOLINT(bugprone-use-after-move): that is what is being tested
  EXPECT_EQ(ReadExactly(moved, 3), (Bytes{2, 3, 4}));

  TcpTransport assigned;
  assigned = std::move(moved);
  EXPECT_EQ(assigned.Write(Bytes{7}), 1);
  EXPECT_EQ(ReadExactly(pair.server, 1), (Bytes{7}));
}

TEST(TcpTransport, WritesMoreThanTheSystemBuffers) {
  TcpPair pair;
  ASSERT_TRUE(pair.server.IsOpen());
  constexpr size_t kTotal = 4U * 1024 * 1024;
  std::atomic<size_t> received{0};
  std::atomic<bool> in_order{true};
  std::thread reader([&] {
    std::array<uint8_t, 4096> piece{};
    size_t total = 0;
    while (total < kTotal) {
      const int n = pair.server.Read(piece, 5000);
      if (n <= 0) {
        break;
      }
      for (int i = 0; i < n; ++i) {
        if (piece[static_cast<size_t>(i)] != static_cast<uint8_t>((total + static_cast<size_t>(i)) % 251)) {
          in_order = false;
        }
      }
      total += static_cast<size_t>(n);
    }
    received = total;
  });
  Bytes chunk(64U * 1024);
  size_t sent = 0;
  while (sent < kTotal) {
    for (size_t i = 0; i < chunk.size(); ++i) {
      chunk[i] = static_cast<uint8_t>((sent + i) % 251);
    }
    ASSERT_EQ(pair.client.Write(chunk), static_cast<int>(chunk.size()));
    sent += chunk.size();
  }
  reader.join();
  EXPECT_EQ(received.load(), kTotal);
  EXPECT_TRUE(in_order.load());
}

TEST(TcpTransport, WriteGivesUpOnAPeerThatDoesNotRead) {
  TcpPair pair;
  ASSERT_TRUE(pair.server.IsOpen());
  pair.client.SetWriteTimeout(50);
  const Bytes chunk(64U * 1024, 0x55);
  int result = 0;
  for (int i = 0; i < 4096 && result >= 0; ++i) {  // up to 256 MB: far more than any system buffers
    result = pair.client.Write(chunk);
  }
  EXPECT_LT(result, 0);
  EXPECT_FALSE(pair.client.IsOpen());
}

TEST(TcpListener, ChoosesAPortAndKeepsItToItself) {
  TcpListener listener("127.0.0.1", 0);
  ASSERT_TRUE(listener.IsOpen());
  EXPECT_NE(listener.Port(), 0);
  EXPECT_NE(listener.Handle(), kNoSocket);
  TcpListener second("127.0.0.1", listener.Port());
  EXPECT_FALSE(second.IsOpen());
  EXPECT_EQ(second.Port(), 0);
  EXPECT_FALSE(second.Accept(0).IsOpen());

  TcpListener moved(std::move(listener));
  EXPECT_TRUE(moved.IsOpen());
  EXPECT_TRUE(TcpTransport::Connect("127.0.0.1", moved.Port(), 5000).IsOpen());
  moved.Close();
  EXPECT_FALSE(moved.IsOpen());
  EXPECT_FALSE(TcpListener("not an address", 0).IsOpen());
}

TEST(TcpListener, AcceptWaitsNoLongerThanAsked) {
  TcpListener listener("127.0.0.1", 0);
  ASSERT_TRUE(listener.IsOpen());
  auto start = Clock::now();
  EXPECT_FALSE(listener.Accept(0).IsOpen());
  EXPECT_LT(MsSince(start), 1000);
  start = Clock::now();
  EXPECT_FALSE(listener.Accept(60).IsOpen());
  EXPECT_GE(MsSince(start), 40);
  EXPECT_LT(MsSince(start), 2000);
}

TEST(TcpTransport, MasterAndSlave) {
  TcpPair pair;
  ASSERT_TRUE(pair.server.IsOpen());
  TcpSlave slave(1);
  Populate(slave);
  std::thread device([&] {
    while (pair.server.IsOpen()) {
      (void)slave.Poll(pair.server, kWaitForever);  // no sleep: woken by each request, and by the end of the connection
    }
  });

  TcpMaster master(pair.client);
  master.SetTimeout(5000);
  for (uint16_t i = 0; i < 200; ++i) {
    ASSERT_TRUE(master.WriteSingleRegister(1, 3, i));
    ASSERT_EQ(master.ReadHoldingRegisters(1, 3, 1), std::vector<uint16_t>{i});
  }
  EXPECT_EQ(master.ReadHoldingRegisters(1, 0, 3), (std::vector<uint16_t>{100, 101, 102}));
  const auto refused = master.ReadHoldingRegisters(1, 50, 1);
  EXPECT_EQ(refused.status(), Status::kException);
  EXPECT_EQ(refused.exception(), ExceptionCode::kIllegalDataAddress);
  EXPECT_TRUE(master.WriteMultipleCoils(1, 0, std::array<bool, 3>{true, false, true}));
  EXPECT_EQ(master.ReadCoils(1, 0, 3), (std::vector<bool>{true, false, true}));

  pair.client.Close();  // the slave's read ends, and with it the thread
  device.join();
  EXPECT_EQ(master.ReadHoldingRegisters(1, 0, 1).status(), Status::kTransportError);
}

TEST(TcpTransport, RtuFramesOverTcp) {
  TcpPair pair;
  ASSERT_TRUE(pair.server.IsOpen());
  RtuSlave slave(7);
  Populate(slave);
  std::thread device([&] {
    while (pair.server.IsOpen()) {
      (void)slave.Poll(pair.server, kWaitForever);
    }
  });
  RtuMaster master(pair.client);
  master.SetTimeout(5000);
  EXPECT_EQ(master.ReadHoldingRegisters(7, 0, 2), (std::vector<uint16_t>{100, 101}));
  pair.client.Close();
  device.join();
}

// ---------------------------------------------------------------------------------------------------------------------
// UDP
// ---------------------------------------------------------------------------------------------------------------------

TEST(UdpTransport, AClosedTransportFails) {
  UdpTransport transport;
  uint8_t buffer[8];
  EXPECT_FALSE(transport.IsOpen());
  EXPECT_EQ(transport.Port(), 0);
  EXPECT_LT(transport.Read(buffer, 0), 0);
  EXPECT_LT(transport.Write(Bytes{1}), 0);
  EXPECT_FALSE(UdpTransport::Connect("no such host.invalid", 502).IsOpen());
  EXPECT_FALSE(UdpTransport::Bind("not an address", 0).IsOpen());
}

TEST(UdpTransport, CarriesDatagramsBothWays) {
  UdpTransport server = UdpTransport::Bind("127.0.0.1", 0);
  ASSERT_TRUE(server.IsOpen());
  ASSERT_NE(server.Port(), 0);
  UdpTransport client = UdpTransport::Connect("127.0.0.1", server.Port());
  ASSERT_TRUE(client.IsOpen());
  EXPECT_NE(client.Port(), 0);
  EXPECT_NE(client.Handle(), kNoSocket);

  // A server has nobody to answer until it has heard from somebody
  EXPECT_LT(server.Write(Bytes{1}), 0);

  ASSERT_EQ(client.Write(Bytes{1, 2, 3, 4, 5}), 5);
  uint8_t buffer[16];
  // A datagram is handed out in the sizes asked for
  ASSERT_EQ(server.Read(core::ByteSpan(buffer, 2), 2000), 2);
  EXPECT_EQ(buffer[1], 2);
  EXPECT_EQ(server.Buffered(), 3U);
  ASSERT_EQ(server.Read(buffer, 0), 3);
  EXPECT_EQ(server.Buffered(), 0U);
  EXPECT_EQ(buffer[2], 5);
  EXPECT_EQ(server.Read(buffer, 0), 0);

  ASSERT_EQ(server.Write(Bytes{9, 8, 7}), 3);
  ASSERT_EQ(client.Read(core::ByteSpan(buffer, 1), 2000), 1);
  EXPECT_EQ(buffer[0], 9);
  // A new request leaves the rest of the old response behind
  ASSERT_EQ(client.Write(Bytes{4}), 1);
  ASSERT_EQ(server.Read(buffer, 2000), 1);
  ASSERT_EQ(server.Write(Bytes{6}), 1);
  ASSERT_EQ(client.Read(buffer, 2000), 1);
  EXPECT_EQ(buffer[0], 6);
}

TEST(UdpTransport, ReadWaitsNoLongerThanAsked) {
  UdpTransport server = UdpTransport::Bind("127.0.0.1", 0);
  ASSERT_TRUE(server.IsOpen());
  uint8_t buffer[8];
  auto start = Clock::now();
  EXPECT_EQ(server.Read(buffer, 0), 0);
  EXPECT_LT(MsSince(start), 1000);
  start = Clock::now();
  EXPECT_EQ(server.Read(buffer, 60), 0);
  EXPECT_GE(MsSince(start), 40);
  EXPECT_LT(MsSince(start), 2000);
}

TEST(UdpTransport, AnAbsentServerIsATimeoutNotAFailure) {
  uint16_t port = 0;
  {
    UdpTransport gone = UdpTransport::Bind("127.0.0.1", 0);
    ASSERT_TRUE(gone.IsOpen());
    port = gone.Port();
  }
  UdpTransport client = UdpTransport::Connect("127.0.0.1", port);
  ASSERT_TRUE(client.IsOpen());
  TcpMaster master(client);
  master.SetTimeout(100);
  master.SetRetries(1);
  EXPECT_EQ(master.ReadHoldingRegisters(1, 0, 1).status(), Status::kTimeout);
  EXPECT_TRUE(client.IsOpen());
}

TEST(UdpTransport, MasterAndSlave) {
  UdpTransport server = UdpTransport::Bind("127.0.0.1", 0);
  ASSERT_TRUE(server.IsOpen());
  UdpTransport client = UdpTransport::Connect("127.0.0.1", server.Port());
  ASSERT_TRUE(client.IsOpen());
  TcpSlave slave(1);
  Populate(slave);
  std::atomic<bool> stop{false};
  std::thread device([&] {
    while (!stop) {
      (void)slave.Poll(server, 20);
    }
  });

  TcpMaster master(client);
  master.SetTimeout(2000);
  master.SetRetries(2);
  for (uint16_t i = 0; i < 100; ++i) {
    ASSERT_TRUE(master.WriteSingleRegister(1, 3, i));
    ASSERT_EQ(master.ReadHoldingRegisters(1, 3, 1), std::vector<uint16_t>{i});
  }
  EXPECT_EQ(master.ReadHoldingRegisters(1, 50, 1).exception(), ExceptionCode::kIllegalDataAddress);
  // Datagrams near the largest a Modbus frame makes, read in pieces at both ends
  slave.AddHoldingRegisters({100, 123});
  const std::vector<uint16_t> values(123, 321);
  EXPECT_TRUE(master.WriteMultipleRegisters(1, 100, values));
  EXPECT_EQ(master.ReadHoldingRegisters(1, 100, 123), values);
  stop = true;
  device.join();
}

TEST(UdpTransport, MovingKeepsTheSocket) {
  UdpTransport server = UdpTransport::Bind("127.0.0.1", 0);
  ASSERT_TRUE(server.IsOpen());
  const uint16_t port = server.Port();
  UdpTransport moved(std::move(server));
  EXPECT_TRUE(moved.IsOpen());
  EXPECT_EQ(moved.Port(), port);
  UdpTransport assigned;
  assigned = std::move(moved);
  UdpTransport client = UdpTransport::Connect("127.0.0.1", port);
  ASSERT_EQ(client.Write(Bytes{1}), 1);
  uint8_t buffer[4];
  EXPECT_EQ(assigned.Read(buffer, 2000), 1);
}

// ---------------------------------------------------------------------------------------------------------------------
// Serial ports
// ---------------------------------------------------------------------------------------------------------------------

TEST(SerialTransport, AClosedTransportFails) {
  SerialTransport port;
  uint8_t buffer[8];
  EXPECT_FALSE(port.IsOpen());
  EXPECT_LT(port.Read(buffer, 0), 0);
  EXPECT_LT(port.Write(Bytes{1}), 0);
  EXPECT_FALSE(port.Flush());
  port.DiscardInput();
  port.Close();

  SerialTransport missing("no-such-serial-port-here", 19200);
  EXPECT_FALSE(missing.IsOpen());
  EXPECT_FALSE(missing.Open("no-such-serial-port-here", 9600, 'N', 8, 2));
}

#ifndef _WIN32

namespace {

/** @brief A pseudo-terminal: what is written to one end can be read at the other, as with a serial cable. */
class Pty {
 public:
  Pty()
      : master_(::posix_openpt(O_RDWR | O_NOCTTY)) {
    if (master_ >= 0 && ::grantpt(master_) == 0 && ::unlockpt(master_) == 0) {
      const char *name = ::ptsname(master_);
      device_ = name != nullptr ? name : "";
    }
  }
  ~Pty() { CloseFarEnd(); }
  Pty(const Pty &) = delete;
  Pty &operator=(const Pty &) = delete;

  /** @brief The device to open as a serial port; empty if this system gave none. */
  const std::string &Device() const { return device_; }

  void Send(const Bytes &bytes) const {
    EXPECT_EQ(::write(master_, bytes.data(), bytes.size()), static_cast<ssize_t>(bytes.size()));
  }

  /** @brief What arrives at the far end, until `count` bytes are there or nothing arrives for `wait_ms`. */
  Bytes Receive(size_t count, int wait_ms = 2000) const {
    Bytes received;
    while (received.size() < count) {
      pollfd watched{master_, POLLIN, 0};
      if (::poll(&watched, 1, wait_ms) <= 0) {
        break;
      }
      uint8_t piece[64];
      const ssize_t n = ::read(master_, piece, std::min(sizeof(piece), count - received.size()));
      if (n <= 0) {
        break;
      }
      received.insert(received.end(), piece, piece + n);
    }
    return received;
  }

  void CloseFarEnd() {
    if (master_ >= 0) {
      ::close(master_);
      master_ = -1;
    }
  }

 private:
  int master_;
  std::string device_;
};

}  // namespace

TEST(SerialTransport, CarriesBytesBothWaysUnchanged) {
  Pty pty;
  ASSERT_FALSE(pty.Device().empty());
  SerialTransport port(pty.Device(), 19200);
  ASSERT_TRUE(port.IsOpen());

  // Every byte value, including the ones a terminal would translate or act on
  Bytes all(256);
  for (size_t i = 0; i < all.size(); ++i) {
    all[i] = static_cast<uint8_t>(i);
  }
  pty.Send(all);
  EXPECT_EQ(ReadExactly(port, all.size()), all);
  EXPECT_EQ(port.Write(all), 256);
  EXPECT_EQ(pty.Receive(all.size()), all);
  // After the other end has taken it: on some systems a pseudo-terminal counts as drained only then
  EXPECT_TRUE(port.Flush());
}

TEST(SerialTransport, ReadWaitsNoLongerThanAsked) {
  Pty pty;
  SerialTransport port(pty.Device(), 9600, 'N', 8, 2);
  ASSERT_TRUE(port.IsOpen());
  uint8_t buffer[8];
  auto start = Clock::now();
  EXPECT_EQ(port.Read(buffer, 0), 0);
  EXPECT_LT(MsSince(start), 1000);
  start = Clock::now();
  EXPECT_EQ(port.Read(buffer, 60), 0);
  EXPECT_GE(MsSince(start), 40);
  EXPECT_LT(MsSince(start), 2000);

  std::thread sender([&pty] {
    SleepMs(30);
    pty.Send({0x11, 0x22});
  });
  start = Clock::now();
  EXPECT_GT(port.Read(buffer, 10000), 0);
  EXPECT_LT(MsSince(start), 5000);
  EXPECT_EQ(buffer[0], 0x11);
  sender.join();
}

TEST(SerialTransport, DiscardsInputWhenAsked) {
  Pty pty;
  SerialTransport port(pty.Device(), 19200);
  ASSERT_TRUE(port.IsOpen());
  pty.Send({1, 2, 3, 4});
  uint8_t buffer[8];
  ASSERT_EQ(port.Read(core::ByteSpan(buffer, 1), 2000), 1);
  port.DiscardInput();
  EXPECT_EQ(port.Read(buffer, 50), 0);
  pty.Send({5});
  EXPECT_EQ(ReadExactly(port, 1), (Bytes{5}));
}

TEST(SerialTransport, RefusesSettingsItCannotApply) {
  Pty pty;
  ASSERT_FALSE(pty.Device().empty());
  EXPECT_FALSE(SerialTransport(pty.Device(), 19200, 'X').IsOpen());
  EXPECT_FALSE(SerialTransport(pty.Device(), 19200, 'E', 9).IsOpen());
  EXPECT_FALSE(SerialTransport(pty.Device(), 19200, 'E', 8, 3).IsOpen());
  EXPECT_FALSE(SerialTransport(pty.Device(), 0).IsOpen());
#ifdef __linux__
  EXPECT_FALSE(SerialTransport(pty.Device(), 12345).IsOpen());  // not a rate termios has a name for
#endif
  for (char parity : {'E', 'O', 'N', 'e', 'o', 'n'}) {
    for (int data_bits : {7, 8}) {
      for (int stop_bits : {1, 2}) {
        EXPECT_TRUE(SerialTransport(pty.Device(), 115200, parity, data_bits, stop_bits).IsOpen())
            << parity << data_bits << stop_bits;
      }
    }
  }
}

TEST(SerialTransport, ReportsAPortThatHasGone) {
  Pty pty;
  SerialTransport port(pty.Device(), 19200);
  ASSERT_TRUE(port.IsOpen());
  pty.CloseFarEnd();
  uint8_t buffer[8];
  const auto start = Clock::now();
  EXPECT_LT(port.Read(buffer, 5000), 0);
  EXPECT_LT(MsSince(start), 3000);
  EXPECT_LT(port.Read(buffer, 0), 0);
}

TEST(SerialTransport, MovingAndReopening) {
  Pty pty;
  Pty other;
  SerialTransport port(pty.Device(), 19200);
  ASSERT_TRUE(port.IsOpen());
  SerialTransport moved(std::move(port));
  EXPECT_TRUE(moved.IsOpen());
  EXPECT_FALSE(port.IsOpen());  // NOLINT(bugprone-use-after-move): that is what is being tested
  SerialTransport assigned;
  assigned = std::move(moved);
  pty.Send({7});
  EXPECT_EQ(ReadExactly(assigned, 1), (Bytes{7}));

  ASSERT_TRUE(assigned.Open(other.Device(), 9600, 'N'));
  other.Send({8});
  EXPECT_EQ(ReadExactly(assigned, 1), (Bytes{8}));
}

TEST(SerialTransport, AnRtuSlaveOnASerialPort) {
  Pty pty;
  SerialTransport port(pty.Device(), 19200);
  ASSERT_TRUE(port.IsOpen());
  RtuSlave slave(1);
  Populate(slave);
  std::atomic<bool> stop{false};
  std::thread device([&] {
    while (!stop) {
      (void)slave.Poll(port, 20);
    }
  });

  uint8_t frame[core::RtuFraming::kMaxAduSize];
  const Bytes request{0x03, 0x00, 0x00, 0x00, 0x02};
  size_t size = core::RtuFraming::Encode(core::Adu(1, 0, request), frame);
  pty.Send(Bytes(frame, frame + size));
  const Bytes response{0x03, 0x04, 0x00, 100, 0x00, 101};
  size = core::RtuFraming::Encode(core::Adu(1, 0, response), frame);
  EXPECT_EQ(pty.Receive(size), Bytes(frame, frame + size));
  stop = true;
  device.join();
}

TEST(SerialTransport, MasterAndSlaveOnTwoPorts) {
  // Two pseudo-terminals with a thread between them that copies each one's output to the other: a cable
  Pty near;
  Pty far;
  SerialTransport master_port(near.Device(), 115200);
  SerialTransport slave_port(far.Device(), 115200);
  ASSERT_TRUE(master_port.IsOpen());
  ASSERT_TRUE(slave_port.IsOpen());
  std::atomic<bool> stop{false};
  std::thread cable([&] {
    while (!stop) {
      const Bytes there = near.Receive(64, 5);
      if (!there.empty()) {
        far.Send(there);
      }
    }
  });
  std::thread back([&] {
    while (!stop) {
      const Bytes here = far.Receive(64, 5);
      if (!here.empty()) {
        near.Send(here);
      }
    }
  });
  RtuSlave slave(1);
  Populate(slave);
  std::thread device([&] {
    while (!stop) {
      (void)slave.Poll(slave_port, 20);
    }
  });

  RtuMaster master(master_port);
  master.SetTimeout(3000);
  for (uint16_t i = 0; i < 20; ++i) {
    ASSERT_TRUE(master.WriteSingleRegister(1, 3, i));
    ASSERT_EQ(master.ReadHoldingRegisters(1, 3, 1), std::vector<uint16_t>{i});
  }
  stop = true;
  device.join();
  cable.join();
  back.join();
}

#endif  // not Windows
