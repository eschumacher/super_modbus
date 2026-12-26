// The TCP, UDP and serial transports of super-modbus-transports, against the real operating system
#ifdef _WIN32
// Before anything else can include <windows.h>, which would bring the old Winsock with it
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#endif
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <gtest/gtest.h>
#include <thread>
#include <vector>
#include <string>
#include "rs485.hpp"
#include "super_modbus/super_modbus.hpp"
#include "super_modbus/transports/serial_transport.hpp"
#include "super_modbus/transports/tcp_transport.hpp"
#include "super_modbus/transports/udp_transport.hpp"

#ifndef _WIN32
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <stdlib.h>
#include <sys/socket.h>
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

/** @brief A socket option of a transport's socket, as the operating system reports it; -1 if it does not. */
int SocketOption(const TcpTransport &transport, int level, int name) {
  int value = 0;
#ifdef _WIN32
  int size = sizeof(value);
  const int result =
      ::getsockopt(static_cast<SOCKET>(transport.Handle()), level, name, reinterpret_cast<char *>(&value), &size);
#else
  socklen_t size = sizeof(value);
  const int result = ::getsockopt(static_cast<int>(transport.Handle()), level, name, &value, &size);
#endif
  return result == 0 ? value : -1;
}

/** @brief A port of this machine that nobody listens on. */
uint16_t UnusedPort() {
  const TcpListener listener("127.0.0.1", 0);
  return listener.Port();
}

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

TEST(TcpTransport, ReconnectsToWhereItConnected) {
  TcpListener listener("127.0.0.1", 0);
  TcpTransport client = TcpTransport::Connect("127.0.0.1", listener.Port(), 5000);
  TcpTransport server = listener.Accept(5000);
  ASSERT_TRUE(client.IsOpen());
  ASSERT_TRUE(server.IsOpen());
  EXPECT_EQ(client.Connects(), 1U);

  // The device sends something and restarts; half of it has been read when the connection is made again
  ASSERT_EQ(server.Write(Bytes{1, 2}), 2);
  server.Close();
  uint8_t buffer[8];
  ASSERT_EQ(client.Read(core::ByteSpan(buffer, 1), 5000), 1);
  EXPECT_TRUE(client.Reconnect());
  EXPECT_EQ(client.Connects(), 2U);
  server = listener.Accept(5000);
  ASSERT_TRUE(server.IsOpen());
  EXPECT_EQ(client.Buffered(), 0U);
  EXPECT_EQ(client.Read(buffer, 0), 0);  // what the old connection delivered is no part of the new one
  EXPECT_EQ(client.Write(Bytes{7}), 1);
  EXPECT_EQ(ReadExactly(server, 1), (Bytes{7}));

  // Moving takes the address along
  TcpTransport moved(std::move(client));
  EXPECT_TRUE(moved.Reconnect());
  EXPECT_EQ(moved.Connects(), 3U);
  EXPECT_FALSE(client.Reconnect());  // NOLINT(bugprone-use-after-move): that is what is being tested

  // A socket that was handed over, and a transport that never connected, have nowhere to connect to
  EXPECT_FALSE(server.Reconnect());
  EXPECT_TRUE(server.IsOpen());
  EXPECT_EQ(server.Connects(), 0U);
  TcpTransport closed;
  EXPECT_FALSE(closed.Reconnect());
}

TEST(TcpTransport, AMasterRecoversByItselfWhenTheDeviceComesBack) {
  TcpListener listener("127.0.0.1", 0);
  ASSERT_TRUE(listener.IsOpen());
  TcpSlave slave(1);
  Populate(slave);
  std::atomic<int> connections{0};
  // A device that answers one request, restarts (which closes the connection), and then stays up
  std::thread device([&] {
    for (int life = 0; life < 2; ++life) {
      TcpTransport connection = listener.Accept(20000);
      if (!connection.IsOpen()) {
        return;
      }
      ++connections;
      if (life == 0) {
        (void)slave.Poll(connection, 20000);
        continue;
      }
      while (connection.IsOpen()) {
        (void)slave.Poll(connection, kWaitForever);
      }
    }
  });

  TcpTransport transport = TcpTransport::Connect("127.0.0.1", listener.Port(), 5000);
  transport.SetAutoReconnect(true, 0);
  TcpMaster master(transport);
  master.SetTimeout(5000);
  EXPECT_EQ(master.ReadHoldingRegisters(1, 0, 1), std::vector<uint16_t>{100});

  // The request that finds the connection gone fails ...
  EXPECT_EQ(master.ReadHoldingRegisters(1, 0, 1).status(), Status::kTransportError);
  EXPECT_FALSE(transport.IsOpen());
  // ... and the next one connects again
  EXPECT_EQ(master.ReadHoldingRegisters(1, 1, 1), std::vector<uint16_t>{101});
  EXPECT_EQ(master.ReadHoldingRegisters(1, 2, 1), std::vector<uint16_t>{102});
  EXPECT_EQ(transport.Connects(), 2U);
  EXPECT_EQ(connections, 2);
  EXPECT_EQ(master.Counters().ok, 3U);
  EXPECT_EQ(master.Counters().aborted, 1U);

  transport.SetAutoReconnect(false);
  transport.Close();  // the slave's read ends, and with it the thread
  device.join();
  EXPECT_EQ(master.ReadHoldingRegisters(1, 0, 1).status(), Status::kTransportError);
  EXPECT_EQ(transport.Connects(), 2U);  // closed, and told to stay so
}

TEST(TcpTransport, AFailedReconnectionIsNotRepeatedBeforeItsInterval) {
  const uint16_t port = UnusedPort();
  TcpTransport transport = TcpTransport::Connect("127.0.0.1", port, 3000);
  ASSERT_FALSE(transport.IsOpen());
  EXPECT_EQ(transport.Connects(), 0U);

  // The device comes up. Whether a write connects to it shows whether a connection was tried.
  TcpListener listener("127.0.0.1", port);
  ASSERT_TRUE(listener.IsOpen());
  EXPECT_LT(transport.Write(Bytes{1}), 0);  // not asked to reconnect

  transport.SetAutoReconnect(true, 600000);
  EXPECT_LT(transport.Write(Bytes{1}), 0);  // the attempt in Connect() has just failed: not again for ten minutes
  EXPECT_LT(transport.Write(Bytes{1}), 0);
  EXPECT_FALSE(transport.IsOpen());
  EXPECT_EQ(transport.Connects(), 0U);

  transport.SetAutoReconnect(true, 0);
  EXPECT_EQ(transport.Write(Bytes{4, 5}), 2);
  EXPECT_EQ(transport.Connects(), 1U);
  TcpTransport server = listener.Accept(5000);
  ASSERT_TRUE(server.IsOpen());
  EXPECT_EQ(ReadExactly(server, 2), (Bytes{4, 5}));

  // A connection that is lost is made again at once, whatever the interval: nothing has failed yet
  transport.SetAutoReconnect(true, 600000);
  server.Close();
  uint8_t buffer[8];
  EXPECT_LT(transport.Read(buffer, 5000), 0);
  EXPECT_EQ(transport.Write(Bytes{6}), 1);
  EXPECT_EQ(transport.Connects(), 2U);
  server = listener.Accept(5000);
  EXPECT_EQ(ReadExactly(server, 1), (Bytes{6}));
}

TEST(TcpTransport, KeepAliveIsSetOnThisAndEveryLaterConnection) {
  TcpListener listener("127.0.0.1", 0);
  TcpTransport client = TcpTransport::Connect("127.0.0.1", listener.Port(), 5000);
  ASSERT_TRUE(client.IsOpen());
  EXPECT_EQ(SocketOption(client, SOL_SOCKET, SO_KEEPALIVE), 0);

  const auto expect_on = [&client] {
    EXPECT_GT(SocketOption(client, SOL_SOCKET, SO_KEEPALIVE), 0);
#if defined(__linux__)
    EXPECT_EQ(SocketOption(client, IPPROTO_TCP, TCP_KEEPIDLE), 7);
    EXPECT_EQ(SocketOption(client, IPPROTO_TCP, TCP_KEEPINTVL), 3);
    EXPECT_EQ(SocketOption(client, IPPROTO_TCP, TCP_KEEPCNT), 4);
    EXPECT_EQ(SocketOption(client, IPPROTO_TCP, TCP_USER_TIMEOUT), (7 + 3 * 4) * 1000);
#elif defined(__APPLE__)
    EXPECT_EQ(SocketOption(client, IPPROTO_TCP, TCP_KEEPALIVE), 7);
    EXPECT_EQ(SocketOption(client, IPPROTO_TCP, TCP_KEEPINTVL), 3);
    EXPECT_EQ(SocketOption(client, IPPROTO_TCP, TCP_KEEPCNT), 4);
#endif
  };
  EXPECT_TRUE(client.SetKeepAlive(7, 3, 4));
  expect_on();
  ASSERT_TRUE(client.Reconnect());
  expect_on();

  EXPECT_TRUE(client.SetKeepAlive(0));
  EXPECT_EQ(SocketOption(client, SOL_SOCKET, SO_KEEPALIVE), 0);
#if defined(__linux__)
  EXPECT_EQ(SocketOption(client, IPPROTO_TCP, TCP_USER_TIMEOUT), 0);
#endif
  ASSERT_TRUE(client.Reconnect());
  EXPECT_EQ(SocketOption(client, SOL_SOCKET, SO_KEEPALIVE), 0);

  // Asked for before there is a connection, it is applied when there is one
  const uint16_t port = UnusedPort();
  TcpTransport later = TcpTransport::Connect("127.0.0.1", port, 3000);
  ASSERT_FALSE(later.IsOpen());
  EXPECT_TRUE(later.SetKeepAlive());
  const TcpListener second("127.0.0.1", port);
  ASSERT_TRUE(second.IsOpen());
  ASSERT_TRUE(later.Reconnect());
  EXPECT_GT(SocketOption(later, SOL_SOCKET, SO_KEEPALIVE), 0);

  // The server's side of a connection can have it too
  TcpTransport server = listener.Accept(5000);
  ASSERT_TRUE(server.IsOpen());
  EXPECT_TRUE(server.SetKeepAlive(7, 3, 4));
  EXPECT_GT(SocketOption(server, SOL_SOCKET, SO_KEEPALIVE), 0);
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
  slave.AddHoldingRegisters({100, 123});  // before the thread that serves the slave starts: a slave is not synchronized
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

namespace {

/** @brief Records what the RS-485 sequence does to a line, and fails where told to. */
struct RecordedLine {
  std::vector<std::string> log;
  int rts_failure{0};    // which call of SetRts() fails, counted from 1; 0: none
  int write_result{-2};  // what Write() returns; -2: everything it was given
  bool drains{true};

  bool SetRts(bool high) {
    log.emplace_back(high ? "rts high" : "rts low");
    ++rts_calls_;
    return rts_calls_ != rts_failure;
  }
  void Wait(uint32_t ms) { log.push_back("wait " + std::to_string(ms)); }
  int Write(core::ByteView data) {
    log.push_back("write " + std::to_string(data.size()));
    return write_result == -2 ? static_cast<int>(data.size()) : write_result;
  }
  bool Drain() {
    log.emplace_back("drain");
    return drains;
  }

 private:
  int rts_calls_{0};
};

using Log = std::vector<std::string>;

}  // namespace

TEST(Rs485, SwitchesToSendingWritesWaitsUntilSentAndSwitchesBack) {
  const Bytes frame{1, 2, 3, 4};
  Rs485Settings settings;
  settings.mode = Rs485Mode::kRts;
  settings.delay_before_send_ms = 2;
  settings.delay_after_send_ms = 3;
  RecordedLine line;
  EXPECT_EQ(detail::SendWithDirection(line, frame, settings), 4);
  EXPECT_EQ(line.log, (Log{"rts high", "wait 2", "write 4", "drain", "wait 3", "rts low"}));

  // A transceiver that sends while RTS is low, and needs no time
  settings.rts_high_to_send = false;
  settings.delay_before_send_ms = 0;
  settings.delay_after_send_ms = 0;
  RecordedLine inverted;
  EXPECT_EQ(detail::SendWithDirection(inverted, frame, settings), 4);
  EXPECT_EQ(inverted.log, (Log{"rts low", "write 4", "drain", "rts high"}));
}

TEST(Rs485, GoesBackToReceivingWhateverFails) {
  // A transceiver left sending silences every other device on the bus
  const Bytes frame{1, 2, 3, 4};
  Rs485Settings settings;
  settings.mode = Rs485Mode::kRts;
  settings.delay_before_send_ms = 2;
  settings.delay_after_send_ms = 3;

  RecordedLine write_fails;
  write_fails.write_result = -1;
  EXPECT_LT(detail::SendWithDirection(write_fails, frame, settings), 0);
  EXPECT_EQ(write_fails.log, (Log{"rts high", "wait 2", "write 4", "rts low"}));

  RecordedLine writes_half;
  writes_half.write_result = 2;
  EXPECT_LT(detail::SendWithDirection(writes_half, frame, settings), 0);
  EXPECT_EQ(writes_half.log, (Log{"rts high", "wait 2", "write 4", "rts low"}));

  RecordedLine drain_fails;
  drain_fails.drains = false;
  EXPECT_LT(detail::SendWithDirection(drain_fails, frame, settings), 0);
  EXPECT_EQ(drain_fails.log, (Log{"rts high", "wait 2", "write 4", "drain", "rts low"}));

  // RTS cannot be set: nothing is written into a line that is not switched to sending
  RecordedLine no_rts;
  no_rts.rts_failure = 1;
  EXPECT_LT(detail::SendWithDirection(no_rts, frame, settings), 0);
  EXPECT_EQ(no_rts.log, (Log{"rts high"}));

  // RTS cannot be set back: the frame is out, but the port is of no further use, and the caller is told
  RecordedLine stuck;
  stuck.rts_failure = 2;
  EXPECT_LT(detail::SendWithDirection(stuck, frame, settings), 0);
  EXPECT_EQ(stuck.log, (Log{"rts high", "wait 2", "write 4", "drain", "wait 3", "rts low"}));
}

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

TEST(SerialTransport, Rs485IsRefusedWhereThePortCannotDoIt) {
  Rs485Settings by_rts;
  by_rts.mode = Rs485Mode::kRts;
  Rs485Settings by_driver;
  by_driver.mode = Rs485Mode::kDriver;

  SerialTransport closed;
  EXPECT_FALSE(closed.SetRs485(by_rts));
  EXPECT_FALSE(closed.SetRs485(Rs485Settings{}));

  Pty pty;
  ASSERT_FALSE(pty.Device().empty());
  SerialTransport port(pty.Device(), 19200);
  ASSERT_TRUE(port.IsOpen());
  EXPECT_EQ(port.GetRs485().mode, Rs485Mode::kOff);
  EXPECT_TRUE(port.SetRs485(Rs485Settings{}));  // off is what every port can do

  // A pseudo-terminal's driver has no RS-485 mode
  EXPECT_FALSE(port.SetRs485(by_driver));
  EXPECT_EQ(port.GetRs485().mode, Rs485Mode::kOff);

  // Nor has it an RTS line, on Linux. Other systems may pretend it has.
  const bool has_rts = port.SetRs485(by_rts);
#ifdef __linux__
  EXPECT_FALSE(has_rts);
#endif
  EXPECT_EQ(port.GetRs485().mode, has_rts ? Rs485Mode::kRts : Rs485Mode::kOff);

  // Off again before writing: with RTS switching a write waits until the bytes are out, and on some systems a
  // pseudo-terminal counts as drained only when the other end has taken them, which this thread does afterwards
  EXPECT_TRUE(port.SetRs485(Rs485Settings{}));
  EXPECT_EQ(port.GetRs485().mode, Rs485Mode::kOff);

  // Refused or not, the port goes on carrying bytes
  EXPECT_EQ(port.Write(Bytes{1, 2, 3}), 3);
  EXPECT_EQ(pty.Receive(3), (Bytes{1, 2, 3}));
  EXPECT_TRUE(port.Flush());

  // A port that is opened again starts with it off
  ASSERT_TRUE(port.Open(pty.Device(), 9600));
  EXPECT_EQ(port.GetRs485().mode, Rs485Mode::kOff);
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
