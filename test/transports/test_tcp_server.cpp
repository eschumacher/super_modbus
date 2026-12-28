// TcpServer: one thread serving many Modbus TCP clients, against real sockets on this machine
#ifdef _WIN32
// Before anything else can include <windows.h>, which would bring the old Winsock with it
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#else
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#endif
#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <algorithm>
#include <cstdint>
#include <functional>
#include <gtest/gtest.h>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#include "super_modbus/super_modbus.hpp"
#include "super_modbus/transports/tcp_server.hpp"
#include "super_modbus/transports/tcp_transport.hpp"

using namespace supermb;  // NOLINT(google-build-using-namespace)
using core::Status;

namespace {

using Bytes = std::vector<uint8_t>;
using Clock = std::chrono::steady_clock;

int64_t MsSince(Clock::time_point start) {
  return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count();
}

/** @brief A slave with holding registers 0 to 199, and a server for it that listens on a port of this machine. */
struct Served {
  Served()
      : slave(1),
        server((slave.AddHoldingRegisters({0, 200}), slave)) {
    EXPECT_TRUE(server.Listen("127.0.0.1", 0));
  }

  [[nodiscard]] TcpTransport Connect() const { return TcpTransport::Connect("127.0.0.1", server.Port(), 5000); }

  /** @brief Serve until `finished` says so, for 10 s at most. */
  template <typename Finished>
  bool PollUntil(Finished finished) {
    const auto start = Clock::now();
    while (!finished()) {
      if (MsSince(start) > 10000) {
        return false;
      }
      (void)server.Poll(10);
    }
    return true;
  }

  /** @brief Serve while `work` runs in a thread of its own, as a client would. */
  template <typename Work>
  void While(Work work) {
    std::atomic<bool> finished{false};
    std::thread client([&] {
      work();
      finished = true;
    });
    EXPECT_TRUE(PollUntil([&] { return finished.load(); }));
    client.join();
  }

  TcpSlave slave;
  TcpServer server;
};

/** @brief The Modbus TCP request "read `count` holding registers from `address`". */
Bytes ReadRequest(uint16_t transaction, uint16_t address, uint16_t count, uint8_t unit = 1) {
  return Bytes{static_cast<uint8_t>(transaction >> 8),
               static_cast<uint8_t>(transaction),
               0,
               0,
               0,
               6,
               unit,
               0x03,
               static_cast<uint8_t>(address >> 8),
               static_cast<uint8_t>(address),
               static_cast<uint8_t>(count >> 8),
               static_cast<uint8_t>(count)};
}

/** @brief Read what has arrived, waiting `wait_ms` for the first of it. */
Bytes ReadSome(TcpTransport &transport, uint32_t wait_ms) {
  std::array<uint8_t, 1024> piece{};
  const int n = transport.Read(core::ByteSpan(piece.data(), piece.size()), wait_ms);
  return n > 0 ? Bytes(piece.begin(), piece.begin() + n) : Bytes();
}

/** @brief Whether the connection of `transport` has been closed by the other side, serving while finding out. */
bool IsDisconnected(Served &served, TcpTransport &transport) {
  std::array<uint8_t, 64> piece{};
  int result = 0;
  const bool told = served.PollUntil([&] {
    result = transport.Read(core::ByteSpan(piece.data(), piece.size()), 0);
    return result < 0;
  });
  return told;
}

/** @brief Send one request and serve until its response is there. */
Bytes Ask(Served &served, TcpTransport &transport, const Bytes &request) {
  EXPECT_EQ(transport.Write(request), static_cast<int>(request.size()));
  Bytes response;
  (void)served.PollUntil([&] {
    const Bytes piece = ReadSome(transport, 0);
    response.insert(response.end(), piece.begin(), piece.end());
    return !response.empty();
  });
  return response;
}

/**
 * @brief Send without waiting, and without minding what does not fit: for a client that goes on asking after the
 *        server has stopped listening to it. (TcpTransport::Write() would wait, and then hang up.)
 */
void SendWhatFits(const TcpTransport &transport, const Bytes &data) {
#ifdef _WIN32
  (void)::send(static_cast<SOCKET>(transport.Handle()), reinterpret_cast<const char *>(data.data()),
               static_cast<int>(data.size()), 0);
#else
#ifdef MSG_NOSIGNAL
  const int flags = MSG_NOSIGNAL;
#else
  const int flags = 0;  // the transport has set SO_NOSIGPIPE
#endif
  (void)::send(static_cast<int>(transport.Handle()), data.data(), data.size(), flags);
#endif
}

/** @brief Send a request that gets no answer, and give the server the time to see it. */
void Tell(Served &served, TcpTransport &transport, const Bytes &request) {
  const uint32_t before = served.server.Counters().requests + served.server.Counters().ignored;
  EXPECT_EQ(transport.Write(request), static_cast<int>(request.size()));
  EXPECT_TRUE(
      served.PollUntil([&] { return served.server.Counters().requests + served.server.Counters().ignored != before; }));
  EXPECT_TRUE(ReadSome(transport, 0).empty());
}

const Bytes kTwoZeroRegisters{0, 1, 0, 0, 0, 7, 1, 0x03, 4, 0, 0, 0, 0};

}  // namespace

TEST(TcpServer, ServesTheRegistersOfASlave) {
  Served served;
  ASSERT_TRUE(served.server.IsOpen());
  ASSERT_NE(served.server.Port(), 0);

  bool written = false;
  std::vector<uint16_t> read;
  Status unmapped = Status::kOk;
  served.While([&] {
    TcpTransport transport = served.Connect();
    TcpMaster master(transport);
    const std::vector<uint16_t> values_to_write{111, 222, 333};
    written = static_cast<bool>(master.WriteMultipleRegisters(1, 10, values_to_write));
    const auto values = master.ReadHoldingRegisters(1, 10, 3);
    if (values) {
      read = *values;
    }
    unmapped = master.ReadHoldingRegisters(1, 5000, 1).status();
  });
  EXPECT_TRUE(written);
  EXPECT_EQ(read, (std::vector<uint16_t>{111, 222, 333}));
  EXPECT_EQ(unmapped, Status::kException);
  EXPECT_EQ(served.slave.GetHoldingRegister(11), 222);

  // The client has gone: the server finds out
  EXPECT_TRUE(served.PollUntil([&] { return served.server.Clients() == 0; }));
  const core::ServerCounters counters = served.server.Counters();
  EXPECT_EQ(counters.requests, 3U);
  EXPECT_EQ(counters.replies, 3U);
  EXPECT_EQ(counters.exceptions, 1U);
  EXPECT_EQ(counters.bad_frames, 0U);
  EXPECT_EQ(served.server.Stats().accepted, 1U);
  EXPECT_EQ(served.server.Stats().closed, 1U);
}

TEST(TcpServer, ServesManyClientsAtOnce) {
  constexpr int kClients = 8;
  constexpr int kRounds = 100;
  Served served;
  std::atomic<int> failures{0};
  std::atomic<int> finished{0};
  std::vector<std::thread> clients;
  for (int client = 0; client < kClients; ++client) {
    clients.emplace_back([&, client] {
      TcpTransport transport = served.Connect();
      TcpMaster master(transport);
      master.SetTimeout(5000);
      const auto address = static_cast<uint16_t>(client * 10);
      for (int round = 0; round < kRounds; ++round) {
        const auto value = static_cast<uint16_t>(client * 1000 + round);
        if (!master.WriteSingleRegister(1, address, value)) {
          ++failures;
          continue;
        }
        const auto echoed = master.ReadHoldingRegisters(1, address, 1);
        if (!echoed || echoed->size() != 1 || (*echoed)[0] != value) {
          ++failures;
        }
      }
      ++finished;
    });
  }
  EXPECT_TRUE(served.PollUntil([&] { return finished.load() == kClients; }));
  for (std::thread &client : clients) {
    client.join();
  }
  EXPECT_EQ(failures.load(), 0);
  EXPECT_TRUE(served.PollUntil([&] { return served.server.Clients() == 0; }));
  EXPECT_EQ(served.server.Counters().requests, static_cast<uint32_t>(kClients * kRounds * 2));
  EXPECT_EQ(served.server.Counters().replies, static_cast<uint32_t>(kClients * kRounds * 2));
  EXPECT_EQ(served.server.Stats().accepted, static_cast<uint32_t>(kClients));
  for (int client = 0; client < kClients; ++client) {
    EXPECT_EQ(served.slave.GetHoldingRegister(static_cast<uint16_t>(client * 10)), client * 1000 + kRounds - 1);
  }
}

TEST(TcpServer, ServesADataModelOfYourOwn) {
  class Counter final : public core::DataModel {
   public:
    ExceptionCode ReadInputRegisters(uint16_t address, core::MutableRegisterView out) override {
      for (size_t i = 0; i < out.size(); ++i) {
        out.Set(i, static_cast<uint16_t>(address + i + 1000));
      }
      return ExceptionCode::kNone;
    }
  };
  Counter model;
  TcpServer server(model, 7);
  ASSERT_TRUE(server.Listen("127.0.0.1", 0));

  TcpTransport transport = TcpTransport::Connect("127.0.0.1", server.Port(), 5000);
  const auto ask = [&](uint8_t unit) {
    // Read two input registers from address 5
    const Bytes request{0, 9, 0, 0, 0, 6, unit, 0x04, 0, 5, 0, 2};
    EXPECT_EQ(transport.Write(request), 12);
    Bytes response;
    const auto start = Clock::now();
    while (response.empty() && MsSince(start) < 300) {
      (void)server.Poll(10);
      response = ReadSome(transport, 0);
    }
    return response;
  };
  EXPECT_EQ(ask(7), (Bytes{0, 9, 0, 0, 0, 7, 7, 0x04, 4, 0x03, 0xED, 0x03, 0xEE}));
  EXPECT_EQ(ask(255), (Bytes{0, 9, 0, 0, 0, 7, 255, 0x04, 4, 0x03, 0xED, 0x03, 0xEE}));
  EXPECT_TRUE(ask(9).empty());  // another unit's: not answered
  EXPECT_EQ(server.Counters().ignored, 1U);

  server.SetAcceptAnyUnitId(true);  // also for the clients that are connected
  EXPECT_EQ(ask(9), (Bytes{0, 9, 0, 0, 0, 7, 9, 0x04, 4, 0x03, 0xED, 0x03, 0xEE}));
}

TEST(TcpServer, TakesRequestsInPiecesAndSeveralAtOnce) {
  Served served;
  TcpTransport transport = served.Connect();
  const Bytes request = ReadRequest(1, 0, 2);

  // Half a request is no request yet
  EXPECT_EQ(transport.Write(core::ByteView(request.data(), 5)), 5);
  EXPECT_TRUE(served.PollUntil([&] { return served.server.Clients() == 1; }));
  for (int i = 0; i < 5; ++i) {
    EXPECT_EQ(served.server.Poll(10), 0);
  }
  EXPECT_TRUE(ReadSome(transport, 0).empty());
  EXPECT_EQ(transport.Write(core::ByteView(request.data() + 5, 7)), 7);
  int answered = 0;
  EXPECT_TRUE(served.PollUntil([&] { return (answered += served.server.Poll(10)) == 1; }));
  EXPECT_EQ(ReadSome(transport, 1000), kTwoZeroRegisters);

  // Three requests in one piece: three responses, in their order
  Bytes three;
  for (uint16_t transaction = 2; transaction <= 4; ++transaction) {
    const Bytes one = ReadRequest(transaction, 0, 2);
    three.insert(three.end(), one.begin(), one.end());
  }
  EXPECT_EQ(transport.Write(three), 36);
  Bytes responses;
  EXPECT_TRUE(served.PollUntil([&] {
    const Bytes piece = ReadSome(transport, 0);
    responses.insert(responses.end(), piece.begin(), piece.end());
    return responses.size() >= 39;
  }));
  ASSERT_EQ(responses.size(), 39U);
  for (size_t i = 0; i < 3; ++i) {
    Bytes expected = kTwoZeroRegisters;
    expected[1] = static_cast<uint8_t>(2 + i);
    EXPECT_EQ(Bytes(responses.begin() + static_cast<std::ptrdiff_t>(13 * i),
                    responses.begin() + static_cast<std::ptrdiff_t>(13 * (i + 1))),
              expected);
  }
  EXPECT_EQ(served.server.Counters().requests, 4U);
}

TEST(TcpServer, DisconnectsWhatIsNotModbusAndGoesOnServingTheOthers) {
  Served served;
  TcpTransport good = served.Connect();
  TcpTransport bad = served.Connect();
  EXPECT_EQ(Ask(served, good, ReadRequest(1, 0, 2)), kTwoZeroRegisters);

  const std::string http = "GET / HTTP/1.1\r\n\r\n";
  EXPECT_EQ(bad.Write(core::ByteView(reinterpret_cast<const uint8_t *>(http.data()), http.size())),
            static_cast<int>(http.size()));
  EXPECT_TRUE(IsDisconnected(served, bad));
  EXPECT_EQ(served.server.Stats().not_modbus, 1U);
  EXPECT_EQ(served.server.Clients(), 1U);
  EXPECT_EQ(served.server.Counters().bad_frames, 1U);  // kept from the connection that is gone

  EXPECT_EQ(Ask(served, good, ReadRequest(1, 0, 2)), kTwoZeroRegisters);
}

TEST(TcpServer, MakesRoomForANewClientByDroppingTheMostSilentOne) {
  Served served;
  served.server.SetMaxClients(2);
  TcpTransport first = served.Connect();
  TcpTransport second = served.Connect();
  EXPECT_EQ(Ask(served, first, ReadRequest(1, 0, 2)), kTwoZeroRegisters);
  std::this_thread::sleep_for(std::chrono::milliseconds(5));
  EXPECT_EQ(Ask(served, second, ReadRequest(1, 0, 2)), kTwoZeroRegisters);
  std::this_thread::sleep_for(std::chrono::milliseconds(5));
  EXPECT_EQ(Ask(served, first, ReadRequest(1, 0, 2)), kTwoZeroRegisters);  // now `second` is the more silent one

  TcpTransport third = served.Connect();
  EXPECT_EQ(Ask(served, third, ReadRequest(1, 0, 2)), kTwoZeroRegisters);
  EXPECT_EQ(served.server.Clients(), 2U);
  EXPECT_EQ(served.server.Stats().displaced, 1U);
  EXPECT_TRUE(IsDisconnected(served, second));
  EXPECT_EQ(Ask(served, first, ReadRequest(1, 0, 2)), kTwoZeroRegisters);
  EXPECT_EQ(served.server.Counters().requests, 5U);
}

TEST(TcpServer, DisconnectsClientsThatSendNothingForTooLong) {
  Served served;
  served.server.SetIdleTimeout(60);
  TcpTransport transport = served.Connect();
  const auto asked = Clock::now();  // before the request, so the 60 ms cannot have begun earlier
  EXPECT_EQ(Ask(served, transport, ReadRequest(1, 0, 2)), kTwoZeroRegisters);
  EXPECT_EQ(served.server.Clients(), 1U);

  // A wait far longer than the timeout ends when the client is due
  const auto start = Clock::now();
  while (served.server.Clients() != 0 && MsSince(start) < 5000) {
    (void)served.server.Poll(20000);
  }
  EXPECT_EQ(served.server.Clients(), 0U);
  EXPECT_GE(MsSince(asked), 60);
  EXPECT_LT(MsSince(start), 5000);
  EXPECT_EQ(served.server.Stats().idle, 1U);
  EXPECT_TRUE(IsDisconnected(served, transport));
}

#ifndef _WIN32

/**
 * @brief The server's end of a client's connection, or -1: the socket of this process whose peer is the client.
 *
 * The server does not give its sockets out. The test is in the same process, though, so the descriptor is there to
 * be found. Not on Windows, where sockets are not small numbers.
 */
int ServerEndOf(const TcpTransport &client) {
  sockaddr_in own{};
  socklen_t own_size = sizeof(own);
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): the sockets API works this way
  if (::getsockname(static_cast<int>(client.Handle()), reinterpret_cast<sockaddr *>(&own), &own_size) != 0) {
    return -1;
  }
  for (int descriptor = 0; descriptor < 4096; ++descriptor) {
    sockaddr_in peer{};
    socklen_t peer_size = sizeof(peer);
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    if (::getpeername(descriptor, reinterpret_cast<sockaddr *>(&peer), &peer_size) == 0 && peer.sin_family == AF_INET &&
        peer.sin_port == own.sin_port) {
      return descriptor;
    }
  }
  return -1;
}

int Option(int descriptor, int level, int name) {
  int value = 0;
  socklen_t size = sizeof(value);
  return ::getsockopt(descriptor, level, name, &value, &size) == 0 ? value : -1;
}

/** @brief Whether the operating system probes this connection as told; idle_s 0 means not at all. */
void ExpectKeepAlive(int descriptor, int idle_s, int interval_s, int probes) {
  ASSERT_GE(descriptor, 0);
  if (idle_s == 0) {
    EXPECT_EQ(Option(descriptor, SOL_SOCKET, SO_KEEPALIVE), 0);
    return;
  }
  EXPECT_GT(Option(descriptor, SOL_SOCKET, SO_KEEPALIVE), 0);
#if defined(__linux__)
  EXPECT_EQ(Option(descriptor, IPPROTO_TCP, TCP_KEEPIDLE), idle_s);
  EXPECT_EQ(Option(descriptor, IPPROTO_TCP, TCP_KEEPINTVL), interval_s);
  EXPECT_EQ(Option(descriptor, IPPROTO_TCP, TCP_KEEPCNT), probes);
  EXPECT_EQ(Option(descriptor, IPPROTO_TCP, TCP_USER_TIMEOUT), (idle_s + interval_s * probes) * 1000);
#elif defined(__APPLE__)
  EXPECT_EQ(Option(descriptor, IPPROTO_TCP, TCP_KEEPALIVE), idle_s);
  EXPECT_EQ(Option(descriptor, IPPROTO_TCP, TCP_KEEPINTVL), interval_s);
  EXPECT_EQ(Option(descriptor, IPPROTO_TCP, TCP_KEEPCNT), probes);
#else
  (void)interval_s;
  (void)probes;
#endif
}

TEST(TcpServer, HasTheSystemProbeTheConnectionsItAccepts) {
  Served served;

  // Unless told otherwise: after 60 s of silence, every 10 s, 3 times
  TcpTransport first = served.Connect();
  ASSERT_TRUE(served.PollUntil([&] { return served.server.Clients() == 1; }));
  const int first_end = ServerEndOf(first);
  ExpectKeepAlive(first_end, 60, 10, 3);

  // Other times apply to the clients that connect from then on
  served.server.SetKeepAlive(7, 3, 4);
  TcpTransport second = served.Connect();
  ASSERT_TRUE(served.PollUntil([&] { return served.server.Clients() == 2; }));
  ExpectKeepAlive(ServerEndOf(second), 7, 3, 4);
  ExpectKeepAlive(first_end, 60, 10, 3);

  // And off is off
  served.server.SetKeepAlive(0);
  TcpTransport third = served.Connect();
  ASSERT_TRUE(served.PollUntil([&] { return served.server.Clients() == 3; }));
  ExpectKeepAlive(ServerEndOf(third), 0, 0, 0);

  // The connections work as before
  EXPECT_EQ(Ask(served, first, ReadRequest(1, 0, 2)), kTwoZeroRegisters);
  EXPECT_EQ(Ask(served, second, ReadRequest(1, 0, 2)), kTwoZeroRegisters);
  EXPECT_EQ(Ask(served, third, ReadRequest(1, 0, 2)), kTwoZeroRegisters);
}

#endif  // _WIN32

TEST(TcpServer, AClientThatDoesNotTakeItsRepliesHoldsUpNobodyAndIsDropped) {
  Served served;
  served.server.SetWriteTimeout(100);
  TcpTransport greedy = served.Connect();
  TcpTransport other = served.Connect();
  // 40 requests for 125 registers each: 480 bytes that ask for more than 10000. The replies pile up in the buffers
  // of the operating system, a few megabytes, until the server cannot send any more.
  Bytes batch;
  for (uint16_t i = 0; i < 40; ++i) {
    const Bytes one = ReadRequest(i, 0, 125);
    batch.insert(batch.end(), one.begin(), one.end());
  }
  const auto start = Clock::now();
  int64_t slowest_ms = 0;
  while (served.server.Stats().stalled == 0 && MsSince(start) < 20000) {
    SendWhatFits(greedy, batch);
    (void)served.server.Poll(0);
    const auto asked = Clock::now();
    EXPECT_EQ(Ask(served, other, ReadRequest(1, 0, 2)), kTwoZeroRegisters);
    slowest_ms = std::max(slowest_ms, MsSince(asked));
  }
  EXPECT_EQ(served.server.Stats().stalled, 1U);
  EXPECT_EQ(served.server.Clients(), 1U);
  EXPECT_LT(slowest_ms, 1000);  // nowhere near the time `greedy` was given
  EXPECT_EQ(Ask(served, other, ReadRequest(1, 0, 2)), kTwoZeroRegisters);
}

TEST(TcpServer, TurnsAwayTheClientsItsAcceptFunctionRefuses) {
  struct Door {
    bool open{false};
    std::string address;
    uint16_t port{0};
    int asked{0};
  };
  Door door;
  Served served;
  served.server.SetAccept(
      [](void *context, const TcpClient &client) {
        Door &self = *static_cast<Door *>(context);
        self.address = client.address;
        self.port = client.port;
        ++self.asked;
        return self.open;
      },
      &door);

  TcpTransport refused = served.Connect();
  EXPECT_TRUE(IsDisconnected(served, refused));
  EXPECT_EQ(door.asked, 1);
  EXPECT_EQ(door.address, "127.0.0.1");
  EXPECT_NE(door.port, 0);
  EXPECT_EQ(served.server.Stats().refused, 1U);
  EXPECT_EQ(served.server.Stats().accepted, 0U);
  EXPECT_EQ(served.server.Clients(), 0U);

  door.open = true;
  TcpTransport welcome = served.Connect();
  EXPECT_EQ(Ask(served, welcome, ReadRequest(1, 0, 2)), kTwoZeroRegisters);
  EXPECT_EQ(served.server.Stats().accepted, 1U);

  served.server.SetAccept(nullptr);  // everyone again
  door.open = false;
  TcpTransport anyone = served.Connect();
  EXPECT_EQ(Ask(served, anyone, ReadRequest(1, 0, 2)), kTwoZeroRegisters);
  EXPECT_EQ(door.asked, 2);
}

TEST(TcpServer, TracesAndCountsAllClientsTogether) {
  struct Recorder {
    size_t sent_frames{0};
    size_t received_bytes{0};
    static void Trace(void *recorder, const core::TraceEvent &event) {
      Recorder &self = *static_cast<Recorder *>(recorder);
      if (event.kind == core::TraceKind::kSent) {
        ++self.sent_frames;
      } else {
        self.received_bytes += event.bytes.size();
      }
    }
  };
  Recorder recorder;
  Served served;
  TcpTransport before = served.Connect();
  EXPECT_EQ(Ask(served, before, ReadRequest(1, 0, 2)), kTwoZeroRegisters);  // not traced yet

  served.server.SetTrace(&Recorder::Trace, &recorder);  // for the client that is there and those to come
  TcpTransport after = served.Connect();
  EXPECT_EQ(Ask(served, before, ReadRequest(1, 0, 2)), kTwoZeroRegisters);
  EXPECT_EQ(Ask(served, after, ReadRequest(1, 0, 2)), kTwoZeroRegisters);
  Tell(served, after, ReadRequest(1, 0, 2, 9));  // for another unit: received, not answered
  EXPECT_EQ(recorder.sent_frames, 2U);
  EXPECT_EQ(recorder.received_bytes, 36U);

  core::ServerCounters counters = served.server.Counters();
  EXPECT_EQ(counters.requests, 3U);
  EXPECT_EQ(counters.replies, 3U);
  EXPECT_EQ(counters.ignored, 1U);

  // The same when the clients are gone
  before.Close();
  after.Close();
  EXPECT_TRUE(served.PollUntil([&] { return served.server.Clients() == 0; }));
  counters = served.server.Counters();
  EXPECT_EQ(counters.requests, 3U);
  EXPECT_EQ(counters.ignored, 1U);
  EXPECT_EQ(served.server.Stats().closed, 2U);

  served.server.ResetCounters();
  EXPECT_EQ(served.server.Counters().requests, 0U);
  EXPECT_EQ(served.server.Stats().accepted, 0U);
}

TEST(TcpServer, ClosesAndListensAgain) {
  TcpSlave slave(1);
  TcpServer never_opened(slave);
  EXPECT_FALSE(never_opened.IsOpen());
  EXPECT_EQ(never_opened.Port(), 0);
  EXPECT_LT(never_opened.Poll(0), 0);

  Served served;
  const uint16_t port = served.server.Port();
  // A port that is taken cannot be had
  EXPECT_FALSE(never_opened.Listen("127.0.0.1", port));
  EXPECT_FALSE(never_opened.IsOpen());

  TcpTransport transport = served.Connect();
  EXPECT_EQ(Ask(served, transport, ReadRequest(1, 0, 2)), kTwoZeroRegisters);
  served.server.Close();
  EXPECT_FALSE(served.server.IsOpen());
  EXPECT_EQ(served.server.Clients(), 0U);
  EXPECT_LT(served.server.Poll(0), 0);
  EXPECT_EQ(served.server.Counters().requests, 1U);  // what was counted stays
  std::array<uint8_t, 16> piece{};
  EXPECT_LT(transport.Read(core::ByteSpan(piece.data(), piece.size()), 2000), 0);  // the client was disconnected

  ASSERT_TRUE(served.server.Listen("127.0.0.1", 0));
  TcpTransport again = served.Connect();
  EXPECT_EQ(Ask(served, again, ReadRequest(1, 0, 2)), kTwoZeroRegisters);
}

// Several units behind one address, who is asking, replies that come later, and waking a server that waits

namespace {

/** @brief Holding registers 0 to 99 that remember which client wrote to them last. */
class Registers final : public core::DataModel {
 public:
  explicit Registers(uint16_t first_value = 0) { values[0] = first_value; }

  ExceptionCode ReadHoldingRegisters(uint16_t address, core::MutableRegisterView out) override {
    if (address + out.size() > values.size()) {
      return ExceptionCode::kIllegalDataAddress;
    }
    for (size_t i = 0; i < out.size(); ++i) {
      out.Set(i, values[address + i]);
    }
    return ExceptionCode::kNone;
  }
  ExceptionCode WriteHoldingRegisters(uint16_t address, core::RegisterView in) override {
    if (address + in.size() > values.size()) {
      return ExceptionCode::kIllegalDataAddress;
    }
    for (size_t i = 0; i < in.size(); ++i) {
      values[address + i] = in[i];
    }
    if (server != nullptr) {
      const TcpClient *client = server->CurrentClient();
      written_by = client != nullptr ? client->id : 0;
    }
    return ExceptionCode::kNone;
  }

  std::array<uint16_t, 100> values{};
  const TcpServer *server{nullptr};  // if set: asked who is writing
  uint32_t written_by{0};
};

/** @brief Serve until `finished` says so, for 10 s at most. */
template <typename Finished>
bool PollUntil(TcpServer &server, Finished finished) {
  const auto start = Clock::now();
  while (!finished()) {
    if (MsSince(start) > 10000) {
      return false;
    }
    (void)server.Poll(10);
  }
  return true;
}

/** @brief Send one request and serve until its response is there; empty if none comes in 10 s. */
Bytes AskServer(TcpServer &server, TcpTransport &transport, const Bytes &request) {
  EXPECT_EQ(transport.Write(request), static_cast<int>(request.size()));
  Bytes response;
  (void)PollUntil(server, [&] {
    const Bytes piece = ReadSome(transport, 0);
    response.insert(response.end(), piece.begin(), piece.end());
    return !response.empty();
  });
  return response;
}

uint32_t DealtWith(const TcpServer &server) {
  const core::ServerCounters counters = server.Counters();
  return counters.requests + counters.ignored + counters.deferred;
}

/** @brief Send a request that is to get no answer; true if the server has seen it and nothing came back. */
bool IsNotAnswered(TcpServer &server, TcpTransport &transport, const Bytes &request) {
  const uint32_t before = DealtWith(server);
  EXPECT_EQ(transport.Write(request), static_cast<int>(request.size()));
  EXPECT_TRUE(PollUntil(server, [&] { return DealtWith(server) != before; }));
  for (int i = 0; i < 3; ++i) {
    (void)server.Poll(5);
  }
  return ReadSome(transport, 0).empty();
}

/** @brief The response to ReadRequest(transaction, _, 1, unit) from a register that holds `value`. */
Bytes OneRegister(uint16_t transaction, uint8_t unit, uint16_t value) {
  return Bytes{static_cast<uint8_t>(transaction >> 8), static_cast<uint8_t>(transaction), 0, 0, 0, 5, unit, 0x03, 2,
               static_cast<uint8_t>(value >> 8),       static_cast<uint8_t>(value)};
}

/** @brief The Modbus TCP request "write `value` to holding register `address`". */
Bytes WriteRequest(uint16_t transaction, uint16_t address, uint16_t value, uint8_t unit = 1) {
  return Bytes{static_cast<uint8_t>(transaction >> 8),
               static_cast<uint8_t>(transaction),
               0,
               0,
               0,
               6,
               unit,
               0x06,
               static_cast<uint8_t>(address >> 8),
               static_cast<uint8_t>(address),
               static_cast<uint8_t>(value >> 8),
               static_cast<uint8_t>(value)};
}

/** @brief An exception response. */
Bytes Refusal(uint16_t transaction, uint8_t unit, uint8_t function_code, ExceptionCode code) {
  return Bytes{static_cast<uint8_t>(transaction >> 8),     static_cast<uint8_t>(transaction), 0, 0, 0, 3, unit,
               static_cast<uint8_t>(function_code | 0x80), static_cast<uint8_t>(code)};
}

/** @brief A pump and a tank behind one address, as units 1 and 2. */
struct TwoUnits {
  TwoUnits() {
    EXPECT_TRUE(server.AddUnit(1, pump));
    EXPECT_TRUE(server.AddUnit(2, tank));
    EXPECT_TRUE(server.Listen("127.0.0.1", 0));
  }
  [[nodiscard]] TcpTransport Connect() const { return TcpTransport::Connect("127.0.0.1", server.Port(), 5000); }

  Registers pump{0x1111};
  Registers tank{0x2222};
  TcpServer server;
};

/** @brief What the functions of a server were told, in the order they were told it. */
struct Watcher {
  struct Request {
    uint32_t client;
    uint8_t unit_id;
    uint16_t transaction_id;
    uint8_t function_code;
    Bytes pdu;
    bool known;
  };

  static bool Accept(void *watcher, const TcpClient &client) {
    Watcher &self = *static_cast<Watcher *>(watcher);
    self.connected.push_back(client.id);
    self.addresses.emplace_back(client.address);
    self.ports.push_back(client.port);
    return true;
  }
  static void Gone(void *watcher, const TcpClient &client, TcpDisconnect why) {
    Watcher &self = *static_cast<Watcher *>(watcher);
    self.gone.emplace_back(client.id, why);
    self.gone_addresses.emplace_back(client.address);
  }
  static core::RequestDecision Ask(void *watcher, const TcpRequest &request) {
    Watcher &self = *static_cast<Watcher *>(watcher);
    self.requests.push_back(Request{request.client.id, request.unit_id, request.transaction_id, request.function_code,
                                    Bytes(request.pdu.begin(), request.pdu.end()), request.known});
    self.ids.push_back(request.Id());
    return self.decide ? self.decide(request) : core::RequestDecision::Execute();
  }

  void Watch(TcpServer &server) {
    server.SetAccept(&Watcher::Accept, this);
    server.SetOnDisconnect(&Watcher::Gone, this);
    server.SetOnRequest(&Watcher::Ask, this);
  }

  std::vector<uint32_t> connected;
  std::vector<std::string> addresses;
  std::vector<uint16_t> ports;
  std::vector<std::pair<uint32_t, TcpDisconnect>> gone;
  std::vector<std::string> gone_addresses;
  std::vector<Request> requests;
  std::vector<TcpRequestId> ids;
  std::function<core::RequestDecision(const TcpRequest &)> decide;
};

}  // namespace

TEST(TcpServerUnits, EachUnitAnswersToItsOwnId) {
  TwoUnits site;
  EXPECT_EQ(site.server.Units(), 2U);
  TcpTransport client = site.Connect();
  EXPECT_EQ(AskServer(site.server, client, ReadRequest(1, 0, 1, 1)), OneRegister(1, 1, 0x1111));
  EXPECT_EQ(AskServer(site.server, client, ReadRequest(2, 0, 1, 2)), OneRegister(2, 2, 0x2222));

  EXPECT_EQ(AskServer(site.server, client, WriteRequest(3, 5, 77, 2)), WriteRequest(3, 5, 77, 2));
  EXPECT_EQ(site.tank.values[5], 77);
  EXPECT_EQ(site.pump.values[5], 0) << "the write was for the other unit";

  // Nobody has these ids, and "the device at this address" is not one device here
  for (const uint8_t unit : {uint8_t{3}, uint8_t{0}, uint8_t{255}}) {
    EXPECT_TRUE(IsNotAnswered(site.server, client, ReadRequest(4, 0, 1, unit))) << "unit " << int{unit};
  }
  site.server.SetAcceptAnyUnitId(true);
  EXPECT_TRUE(IsNotAnswered(site.server, client, ReadRequest(5, 0, 1, 3))) << "which of the two would answer?";
  EXPECT_EQ(site.server.Counters().ignored, 4U);
  EXPECT_EQ(site.server.Counters().requests, 3U);
}

TEST(TcpServerUnits, AreAddedAndRemovedWhileClientsAreConnected) {
  TwoUnits site;
  TcpTransport client = site.Connect();
  EXPECT_EQ(AskServer(site.server, client, ReadRequest(1, 0, 1, 1)), OneRegister(1, 1, 0x1111));

  Registers meter(0x3333);
  EXPECT_FALSE(site.server.AddUnit(2, meter)) << "the id is taken";
  EXPECT_TRUE(site.server.AddUnit(3, meter));
  EXPECT_EQ(site.server.Units(), 3U);
  EXPECT_EQ(AskServer(site.server, client, ReadRequest(2, 0, 1, 3)), OneRegister(2, 3, 0x3333));

  EXPECT_FALSE(site.server.RemoveUnit(9));
  EXPECT_TRUE(site.server.RemoveUnit(1));
  EXPECT_EQ(site.server.Units(), 2U);
  EXPECT_TRUE(IsNotAnswered(site.server, client, ReadRequest(3, 0, 1, 1)));
  EXPECT_EQ(AskServer(site.server, client, ReadRequest(4, 0, 1, 2)), OneRegister(4, 2, 0x2222));
  EXPECT_EQ(AskServer(site.server, client, ReadRequest(5, 0, 1, 3)), OneRegister(5, 3, 0x3333));

  // Down to one unit, the address itself answers again
  EXPECT_TRUE(site.server.RemoveUnit(3));
  EXPECT_EQ(AskServer(site.server, client, ReadRequest(6, 0, 1, 255)), OneRegister(6, 255, 0x2222));
}

TEST(TcpServerUnits, AServerWithoutUnitsAnswersNobodyUntilItHasOne) {
  TcpServer server;
  ASSERT_TRUE(server.Listen("127.0.0.1", 0));
  EXPECT_EQ(server.Units(), 0U);
  TcpTransport client = TcpTransport::Connect("127.0.0.1", server.Port(), 5000);
  EXPECT_TRUE(IsNotAnswered(server, client, ReadRequest(1, 0, 1, 1)));

  Registers only(0x4444);
  ASSERT_TRUE(server.AddUnit(7, only));
  // One unit: its id, and the two that mean "the device at this address"
  EXPECT_EQ(AskServer(server, client, ReadRequest(2, 0, 1, 7)), OneRegister(2, 7, 0x4444));
  EXPECT_EQ(AskServer(server, client, ReadRequest(3, 0, 1, 0)), OneRegister(3, 0, 0x4444));
  EXPECT_EQ(AskServer(server, client, ReadRequest(4, 0, 1, 255)), OneRegister(4, 255, 0x4444));
  EXPECT_TRUE(IsNotAnswered(server, client, ReadRequest(5, 0, 1, 8)));
}

TEST(TcpServerUnits, ServesSeveralSlaves) {
  TcpSlave pump(1);
  TcpSlave tank(2);
  pump.AddHoldingRegisters({0, 10});
  tank.AddHoldingRegisters({0, 10});
  (void)pump.SetHoldingRegister(0, 11);
  (void)tank.SetHoldingRegister(0, 22);
  TcpServer server;
  ASSERT_TRUE(server.AddUnit(pump));
  ASSERT_TRUE(server.AddUnit(tank));
  EXPECT_FALSE(server.AddUnit(tank));
  ASSERT_TRUE(server.Listen("127.0.0.1", 0));

  std::atomic<bool> finished{false};
  std::vector<uint16_t> read;
  bool written = false;
  Status absent = Status::kOk;
  std::thread client([&] {
    TcpTransport transport = TcpTransport::Connect("127.0.0.1", server.Port(), 5000);
    TcpMaster master(transport);
    master.SetTimeout(300);
    for (const uint8_t unit : {uint8_t{1}, uint8_t{2}}) {
      const auto values = master.ReadHoldingRegisters(unit, 0, 1);
      read.push_back(values ? (*values)[0] : uint16_t{0xFFFF});
    }
    written = static_cast<bool>(master.WriteSingleRegister(2, 3, 99));
    absent = master.ReadHoldingRegisters(3, 0, 1).status();
    finished = true;
  });
  EXPECT_TRUE(PollUntil(server, [&] { return finished.load(); }));
  client.join();
  EXPECT_EQ(read, (std::vector<uint16_t>{11, 22}));
  EXPECT_TRUE(written);
  EXPECT_EQ(tank.GetHoldingRegister(3), 99);
  EXPECT_EQ(pump.GetHoldingRegister(3), 0);
  EXPECT_EQ(absent, Status::kTimeout) << "nobody answers for a unit that is not there";
}

TEST(TcpServerUnits, AUnitCountsItsRequestsOverAllItsClients) {
  TwoUnits site;
  TcpTransport first = site.Connect();
  TcpTransport second = site.Connect();
  EXPECT_EQ(AskServer(site.server, first, ReadRequest(1, 0, 1, 1)), OneRegister(1, 1, 0x1111));
  EXPECT_EQ(AskServer(site.server, second, ReadRequest(1, 0, 1, 1)), OneRegister(1, 1, 0x1111));
  EXPECT_EQ(AskServer(site.server, second, ReadRequest(1, 0, 1, 2)), OneRegister(1, 2, 0x2222));
  // Function code 11, "get communication event counter": the status word, then the count
  EXPECT_EQ(AskServer(site.server, first, Bytes{0, 2, 0, 0, 0, 2, 1, 0x0B}),
            (Bytes{0, 2, 0, 0, 0, 6, 1, 0x0B, 0, 0, 0, 2}));
  EXPECT_EQ(AskServer(site.server, first, Bytes{0, 3, 0, 0, 0, 2, 2, 0x0B}),
            (Bytes{0, 3, 0, 0, 0, 6, 2, 0x0B, 0, 0, 0, 1}));
}

TEST(TcpServerClients, TheServerTellsWhoConnectsAndWhoLeavesAndWhy) {
  TwoUnits site;
  Watcher watcher;
  watcher.Watch(site.server);
  site.server.SetMaxClients(3);

  TcpTransport hangs_up = site.Connect();
  EXPECT_EQ(AskServer(site.server, hangs_up, ReadRequest(1, 0, 1, 1)), OneRegister(1, 1, 0x1111));
  TcpTransport talks_nonsense = site.Connect();
  EXPECT_TRUE(PollUntil(site.server, [&] { return site.server.Clients() == 2; }));
  TcpTransport is_thrown_out = site.Connect();
  EXPECT_EQ(AskServer(site.server, is_thrown_out, ReadRequest(1, 0, 1, 1)), OneRegister(1, 1, 0x1111));

  // Numbered as they came, each with the address and port it connected from
  EXPECT_EQ(watcher.connected, (std::vector<uint32_t>{1, 2, 3}));
  EXPECT_EQ(watcher.addresses, (std::vector<std::string>{"127.0.0.1", "127.0.0.1", "127.0.0.1"}));
  EXPECT_NE(watcher.ports[0], 0);
  EXPECT_NE(watcher.ports[0], watcher.ports[1]);
  EXPECT_TRUE(watcher.gone.empty());

  hangs_up.Close();
  EXPECT_TRUE(PollUntil(site.server, [&] { return watcher.gone.size() == 1; }));
  const std::string http = "GET / HTTP/1.1\r\n\r\n";
  EXPECT_EQ(talks_nonsense.Write(core::ByteView(reinterpret_cast<const uint8_t *>(http.data()), http.size())),
            static_cast<int>(http.size()));
  EXPECT_TRUE(PollUntil(site.server, [&] { return watcher.gone.size() == 2; }));
  EXPECT_TRUE(site.server.Disconnect(3));
  EXPECT_FALSE(site.server.Disconnect(3)) << "it is gone";
  EXPECT_FALSE(site.server.Disconnect(99));

  const std::vector<std::pair<uint32_t, TcpDisconnect>> expected{
      {1, TcpDisconnect::kClosed}, {2, TcpDisconnect::kNotModbus}, {3, TcpDisconnect::kByServer}};
  EXPECT_EQ(watcher.gone, expected);
  EXPECT_EQ(watcher.gone_addresses, (std::vector<std::string>{"127.0.0.1", "127.0.0.1", "127.0.0.1"}));
  EXPECT_EQ(site.server.Clients(), 0U);
  EXPECT_EQ(site.server.Stats().disconnected, 1U);
  std::array<uint8_t, 16> piece{};
  EXPECT_LT(is_thrown_out.Read(core::ByteSpan(piece.data(), piece.size()), 2000), 0) << "its connection was closed";

  // The next client gets the next number: none is given twice
  TcpTransport later = site.Connect();
  EXPECT_EQ(AskServer(site.server, later, ReadRequest(1, 0, 1, 1)), OneRegister(1, 1, 0x1111));
  EXPECT_EQ(watcher.connected.back(), 4U);
}

TEST(TcpServerClients, AreToldOfWhenTheServerMakesRoomTimesThemOutOrCloses) {
  TwoUnits site;
  Watcher watcher;
  watcher.Watch(site.server);
  site.server.SetMaxClients(1);

  TcpTransport first = site.Connect();
  EXPECT_EQ(AskServer(site.server, first, ReadRequest(1, 0, 1, 1)), OneRegister(1, 1, 0x1111));
  TcpTransport second = site.Connect();
  EXPECT_TRUE(PollUntil(site.server, [&] { return watcher.gone.size() == 1; }));
  EXPECT_EQ(watcher.gone[0], std::make_pair(uint32_t{1}, TcpDisconnect::kDisplaced));

  site.server.SetIdleTimeout(30);
  EXPECT_TRUE(PollUntil(site.server, [&] { return watcher.gone.size() == 2; }));
  EXPECT_EQ(watcher.gone[1], std::make_pair(uint32_t{2}, TcpDisconnect::kIdle));
  site.server.SetIdleTimeout(0);

  TcpTransport third = site.Connect();
  EXPECT_EQ(AskServer(site.server, third, ReadRequest(1, 0, 1, 1)), OneRegister(1, 1, 0x1111));
  site.server.Close();
  ASSERT_EQ(watcher.gone.size(), 3U);
  EXPECT_EQ(watcher.gone[2], std::make_pair(uint32_t{3}, TcpDisconnect::kByServer));
  EXPECT_EQ(site.server.Stats().disconnected, 0U) << "that counts what Disconnect() did";
}

TEST(TcpServerClients, ADataModelAndATraceFunctionCanAskWhoIsBeingServed) {
  struct Tracer {
    static void Trace(void *tracer, const core::TraceEvent &event) {
      Tracer &self = *static_cast<Tracer *>(tracer);
      const TcpClient *client = self.server->CurrentClient();
      (event.kind == core::TraceKind::kReceived ? self.received_from : self.sent_to)
          .push_back(client != nullptr ? client->id : 0);
    }
    const TcpServer *server{nullptr};
    std::vector<uint32_t> received_from;
    std::vector<uint32_t> sent_to;
  };
  TwoUnits site;
  site.pump.server = &site.server;
  Tracer tracer;
  tracer.server = &site.server;
  site.server.SetTrace(&Tracer::Trace, &tracer);
  EXPECT_EQ(site.server.CurrentClient(), nullptr);

  TcpTransport first = site.Connect();
  TcpTransport second = site.Connect();
  EXPECT_EQ(AskServer(site.server, first, WriteRequest(1, 0, 5, 1)), WriteRequest(1, 0, 5, 1));
  EXPECT_EQ(site.pump.written_by, 1U);
  EXPECT_EQ(AskServer(site.server, second, WriteRequest(1, 0, 6, 1)), WriteRequest(1, 0, 6, 1));
  EXPECT_EQ(site.pump.written_by, 2U);
  EXPECT_EQ(AskServer(site.server, first, WriteRequest(2, 0, 7, 1)), WriteRequest(2, 0, 7, 1));
  EXPECT_EQ(site.pump.written_by, 1U);

  EXPECT_EQ(tracer.received_from, (std::vector<uint32_t>{1, 2, 1}));
  EXPECT_EQ(tracer.sent_to, (std::vector<uint32_t>{1, 2, 1}));
  EXPECT_EQ(site.server.CurrentClient(), nullptr) << "nobody is being served now";
}

TEST(TcpServerRequests, TheRequestFunctionIsToldWhoAsksWhichUnitForWhat) {
  TwoUnits site;
  Watcher watcher;
  watcher.Watch(site.server);
  TcpTransport first = site.Connect();
  TcpTransport second = site.Connect();
  EXPECT_EQ(AskServer(site.server, first, ReadRequest(0x0101, 0, 1, 2)), OneRegister(0x0101, 2, 0x2222));
  EXPECT_EQ(AskServer(site.server, second, WriteRequest(0x0202, 4, 9, 1)), WriteRequest(0x0202, 4, 9, 1));
  EXPECT_TRUE(IsNotAnswered(site.server, second, ReadRequest(0x0303, 0, 1, 9)));

  ASSERT_EQ(watcher.requests.size(), 3U);
  EXPECT_EQ(watcher.requests[0].client, 1U);
  EXPECT_EQ(watcher.requests[0].unit_id, 2);
  EXPECT_EQ(watcher.requests[0].transaction_id, 0x0101);
  EXPECT_EQ(watcher.requests[0].function_code, 0x03);
  EXPECT_EQ(watcher.requests[0].pdu, (Bytes{0x03, 0, 0, 0, 1}));
  EXPECT_TRUE(watcher.requests[0].known);

  EXPECT_EQ(watcher.requests[1].client, 2U);
  EXPECT_EQ(watcher.requests[1].unit_id, 1);
  EXPECT_EQ(watcher.requests[1].function_code, 0x06);
  EXPECT_EQ(watcher.requests[1].pdu, (Bytes{0x06, 0, 4, 0, 9}));

  EXPECT_EQ(watcher.requests[2].unit_id, 9);
  EXPECT_FALSE(watcher.requests[2].known) << "no unit here has id 9";

  site.server.SetOnRequest(nullptr);  // also for the clients that are connected
  EXPECT_EQ(AskServer(site.server, first, ReadRequest(1, 0, 1, 1)), OneRegister(1, 1, 0x1111));
  EXPECT_EQ(watcher.requests.size(), 3U);
}

TEST(TcpServerRequests, TheRequestFunctionCanLetOnlySomeClientsWrite) {
  TwoUnits site;
  Watcher watcher;
  watcher.Watch(site.server);
  watcher.decide = [](const TcpRequest &request) {
    const bool is_write = request.function_code == 0x06 || request.function_code == 0x10;
    return is_write && request.client.id != 1 ? core::RequestDecision::Refuse(ExceptionCode::kIllegalFunction)
                                              : core::RequestDecision::Execute();
  };
  TcpTransport trusted = site.Connect();
  EXPECT_EQ(AskServer(site.server, trusted, WriteRequest(1, 0, 5, 1)), WriteRequest(1, 0, 5, 1));
  TcpTransport other = site.Connect();
  EXPECT_EQ(AskServer(site.server, other, WriteRequest(2, 0, 6, 1)),
            Refusal(2, 1, 0x06, ExceptionCode::kIllegalFunction));
  EXPECT_EQ(site.pump.values[0], 5) << "the write that was refused never reached the unit";
  EXPECT_EQ(AskServer(site.server, other, ReadRequest(3, 0, 1, 1)), OneRegister(3, 1, 5)) << "reading is for everyone";
  EXPECT_EQ(site.server.Counters().exceptions, 1U);
}

TEST(TcpServerRequests, TheRequestFunctionDecidesWhatAUnitThatIsNotHereAnswers) {
  TwoUnits site;
  Watcher watcher;
  watcher.Watch(site.server);
  watcher.decide = [](const TcpRequest &request) {
    return request.known ? core::RequestDecision::Execute()
                         : core::RequestDecision::Refuse(ExceptionCode::kGatewayPathUnavailable);
  };
  TcpTransport client = site.Connect();
  EXPECT_EQ(AskServer(site.server, client, ReadRequest(1, 0, 1, 9)),
            Refusal(1, 9, 0x03, ExceptionCode::kGatewayPathUnavailable));
  EXPECT_EQ(AskServer(site.server, client, ReadRequest(2, 0, 1, 2)), OneRegister(2, 2, 0x2222));

  watcher.decide = [](const TcpRequest & /*request*/) { return core::RequestDecision::Ignore(); };
  EXPECT_TRUE(IsNotAnswered(site.server, client, ReadRequest(3, 0, 1, 2)));
  EXPECT_EQ(site.server.Counters().ignored, 1U);
}

TEST(TcpServerRequests, TheRequestFunctionCanDisconnectTheClientThatAsks) {
  TwoUnits site;
  Watcher watcher;
  watcher.Watch(site.server);
  watcher.decide = [&site](const TcpRequest &request) {
    if (request.function_code == 0x06) {
      EXPECT_TRUE(site.server.Disconnect(request.client.id));
      return core::RequestDecision::Ignore();
    }
    return core::RequestDecision::Execute();
  };
  TcpTransport client = site.Connect();
  // A write, and behind it in the same piece a read that must not be answered any more
  Bytes both = WriteRequest(1, 0, 5, 1);
  const Bytes read = ReadRequest(2, 0, 1, 1);
  both.insert(both.end(), read.begin(), read.end());
  EXPECT_EQ(client.Write(both), static_cast<int>(both.size()));
  EXPECT_TRUE(PollUntil(site.server, [&] { return watcher.gone.size() == 1; }));
  EXPECT_EQ(watcher.gone[0], std::make_pair(uint32_t{1}, TcpDisconnect::kByServer));
  EXPECT_EQ(site.pump.values[0], 0x1111) << "the write was not carried out";
  EXPECT_EQ(site.server.Counters().requests, 0U);
  EXPECT_EQ(site.server.Counters().replies, 0U);
  std::array<uint8_t, 16> piece{};
  EXPECT_LT(client.Read(core::ByteSpan(piece.data(), piece.size()), 2000), 0);

  TcpTransport next = site.Connect();
  EXPECT_EQ(AskServer(site.server, next, ReadRequest(3, 0, 1, 2)), OneRegister(3, 2, 0x2222));
}

TEST(TcpServerLateReplies, ARequestThatIsPutOffHoldsUpNobodyAndIsAnsweredLater) {
  TwoUnits site;
  Watcher watcher;
  watcher.Watch(site.server);
  // Unit 40 is somewhere that takes its time, as the devices behind a gateway are
  watcher.decide = [](const TcpRequest &request) {
    return request.unit_id == 40 ? core::RequestDecision::Later() : core::RequestDecision::Execute();
  };
  TcpTransport waits = site.Connect();
  TcpTransport other = site.Connect();

  const Bytes request = ReadRequest(0x0A01, 0, 1, 40);
  EXPECT_EQ(waits.Write(request), 12);
  int put_off = 0;
  for (const auto start = Clock::now(); put_off == 0 && MsSince(start) < 10000;) {
    put_off += site.server.Poll(10);
  }
  EXPECT_EQ(put_off, 1) << "Poll() counts a request that was put off";
  EXPECT_TRUE(ReadSome(waits, 0).empty()) << "nothing is sent yet";
  EXPECT_EQ(waits.Write(WriteRequest(0x0A02, 3, 8, 40)), 12);
  EXPECT_TRUE(PollUntil(site.server, [&] { return site.server.Counters().deferred == 2; }));

  // Meanwhile everyone is served, the client that waits included
  EXPECT_EQ(AskServer(site.server, other, ReadRequest(1, 0, 1, 2)), OneRegister(1, 2, 0x2222));
  EXPECT_EQ(AskServer(site.server, waits, ReadRequest(0x0A03, 0, 1, 1)), OneRegister(0x0A03, 1, 0x1111));

  // The answers, in the order they happen to be ready: each under the transaction id of its request
  ASSERT_EQ(watcher.ids.size(), 4U);
  EXPECT_TRUE(site.server.ReplyException(watcher.ids[1], ExceptionCode::kGatewayTargetDeviceFailedToRespond));
  EXPECT_EQ(ReadSome(waits, 2000), Refusal(0x0A02, 40, 0x06, ExceptionCode::kGatewayTargetDeviceFailedToRespond));
  EXPECT_TRUE(site.server.Reply(watcher.ids[0], Bytes{0x03, 2, 0xAB, 0xCD}));
  EXPECT_EQ(ReadSome(waits, 2000), OneRegister(0x0A01, 40, 0xABCD));

  const core::ServerCounters counters = site.server.Counters();
  EXPECT_EQ(counters.deferred, 2U);
  EXPECT_EQ(counters.requests, 2U);
  EXPECT_EQ(counters.replies, 4U);
  EXPECT_EQ(counters.exceptions, 1U);
}

TEST(TcpServerLateReplies, AReplyForAClientThatIsGoneIsNotSent) {
  TwoUnits site;
  Watcher watcher;
  watcher.Watch(site.server);
  watcher.decide = [](const TcpRequest & /*request*/) { return core::RequestDecision::Later(); };
  {
    TcpTransport client = site.Connect();
    EXPECT_EQ(client.Write(ReadRequest(1, 0, 1, 1)), 12);
    EXPECT_TRUE(PollUntil(site.server, [&] { return site.server.Counters().deferred == 1; }));
  }
  EXPECT_TRUE(PollUntil(site.server, [&] { return site.server.Clients() == 0; }));
  ASSERT_EQ(watcher.ids.size(), 1U);
  EXPECT_FALSE(site.server.Reply(watcher.ids[0], Bytes{0x03, 2, 0, 1}));
  EXPECT_FALSE(site.server.ReplyException(watcher.ids[0], ExceptionCode::kServerDeviceBusy));
  EXPECT_EQ(site.server.Counters().replies, 0U);

  // Nor one that could not be a frame
  TcpTransport client = site.Connect();
  EXPECT_EQ(client.Write(ReadRequest(2, 0, 1, 1)), 12);
  EXPECT_TRUE(PollUntil(site.server, [&] { return site.server.Counters().deferred == 2; }));
  ASSERT_EQ(watcher.ids.size(), 2U);
  const TcpRequestId second = watcher.ids.back();
  EXPECT_FALSE(site.server.Reply(second, Bytes{}));
  EXPECT_FALSE(site.server.Reply(second, Bytes(core::kMaxPduSize + 1, 0x03)));
  EXPECT_TRUE(site.server.Reply(second, Bytes{0x03, 2, 0, 1}));
  EXPECT_EQ(ReadSome(client, 2000), OneRegister(2, 1, 1));
}

TEST(TcpServerLateReplies, TheRequestFunctionCanAnswerARequestItselfAtOnce) {
  TwoUnits site;
  Watcher watcher;
  watcher.Watch(site.server);
  watcher.decide = [&site](const TcpRequest &request) {
    if (request.unit_id != 40) {
      return core::RequestDecision::Execute();
    }
    EXPECT_TRUE(site.server.Reply(request.Id(), Bytes{0x03, 2, 0x12, 0x34}));
    return core::RequestDecision::Later();
  };
  TcpTransport client = site.Connect();
  // Two requests in one piece: the answers keep their order
  Bytes both = ReadRequest(1, 0, 1, 40);
  const Bytes second = ReadRequest(2, 0, 1, 2);
  both.insert(both.end(), second.begin(), second.end());
  EXPECT_EQ(client.Write(both), 24);
  Bytes responses;
  EXPECT_TRUE(PollUntil(site.server, [&] {
    const Bytes piece = ReadSome(client, 0);
    responses.insert(responses.end(), piece.begin(), piece.end());
    return responses.size() >= 22;
  }));
  Bytes expected = OneRegister(1, 40, 0x1234);
  const Bytes after = OneRegister(2, 2, 0x2222);
  expected.insert(expected.end(), after.begin(), after.end());
  EXPECT_EQ(responses, expected);
}

TEST(TcpServerLateReplies, AnAnswerFromAnotherThreadIsHandedOverWithWake) {
  TwoUnits site;
  struct Gateway {
    std::mutex mutex;
    std::vector<TcpRequestId> asked;                      // what the server put off, for the worker
    std::vector<std::pair<TcpRequestId, Bytes>> answers;  // what the worker has ready, for the server
  };
  Gateway gateway;
  site.server.SetOnRequest(
      [](void *context, const TcpRequest &request) {
        if (request.unit_id != 40) {
          return core::RequestDecision::Execute();
        }
        Gateway &self = *static_cast<Gateway *>(context);
        const std::lock_guard<std::mutex> lock(self.mutex);
        self.asked.push_back(request.Id());
        return core::RequestDecision::Later();
      },
      &gateway);

  std::atomic<bool> stop{false};
  // The device behind the gateway: it takes 30 ms over every answer
  std::thread worker([&] {
    while (!stop) {
      std::vector<TcpRequestId> asked;
      {
        const std::lock_guard<std::mutex> lock(gateway.mutex);
        asked.swap(gateway.asked);
      }
      if (asked.empty()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        continue;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(30));
      {
        const std::lock_guard<std::mutex> lock(gateway.mutex);
        for (const TcpRequestId &id : asked) {
          gateway.answers.emplace_back(id, Bytes{0x03, 2, 0x56, 0x78});
        }
      }
      EXPECT_TRUE(site.server.Wake());
    }
  });
  // The server waits without a time limit: only requests and Wake() end its wait
  std::thread serving([&] {
    while (!stop) {
      (void)site.server.Poll(kWaitForever);
      std::vector<std::pair<TcpRequestId, Bytes>> answers;
      {
        const std::lock_guard<std::mutex> lock(gateway.mutex);
        answers.swap(gateway.answers);
      }
      for (const auto &answer : answers) {
        EXPECT_TRUE(site.server.Reply(answer.first, answer.second));
      }
    }
  });

  {
    TcpTransport slow_transport = site.Connect();
    TcpTransport fast_transport = site.Connect();
    TcpMaster slow(slow_transport);
    TcpMaster fast(fast_transport);
    slow.SetTimeout(5000);
    fast.SetTimeout(5000);
    const auto start = Clock::now();  // before the first slow request, so none of the 30 ms can have begun earlier
    std::thread slow_client([&] {
      for (int i = 0; i < 3; ++i) {
        const auto values = slow.ReadHoldingRegisters(40, 0, 1);
        EXPECT_TRUE(values && (*values)[0] == 0x5678);
      }
    });
    // While the slow answers are on their way, the units that are here answer at once
    int64_t slowest_ms = 0;
    for (int i = 0; i < 50; ++i) {
      const auto asked = Clock::now();
      const auto values = fast.ReadHoldingRegisters(2, 0, 1);
      EXPECT_TRUE(values && (*values)[0] == 0x2222);
      slowest_ms = std::max(slowest_ms, MsSince(asked));
    }
    slow_client.join();
    EXPECT_GE(MsSince(start), 60) << "three answers of 30 ms each cannot have come sooner";
    EXPECT_LT(slowest_ms, 1000) << "a unit that is here waited for the one that is not";
  }
  stop = true;
  EXPECT_TRUE(site.server.Wake());
  serving.join();
  worker.join();
}

TEST(TcpServerWake, EndsAWaitWithoutATimeLimit) {
  TwoUnits site;
  EXPECT_TRUE(site.server.CanWake());
  std::atomic<int> returned{-99};
  std::thread serving([&] { returned = site.server.Poll(kWaitForever); });
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  EXPECT_EQ(returned.load(), -99) << "nothing has happened: it is still waiting";
  const auto woken = Clock::now();
  EXPECT_TRUE(site.server.Wake());
  serving.join();
  EXPECT_LT(MsSince(woken), 1000);
  EXPECT_EQ(returned.load(), 0) << "no request was served";
}

TEST(TcpServerWake, BeforeAWaitEndsTheNextOneAndOnlyThatOne) {
  TwoUnits site;
  for (int i = 0; i < 100; ++i) {
    EXPECT_TRUE(site.server.Wake());  // however many: one wait ends
  }
  auto start = Clock::now();
  EXPECT_EQ(site.server.Poll(5000), 0);
  EXPECT_LT(MsSince(start), 1000);

  start = Clock::now();
  EXPECT_EQ(site.server.Poll(60), 0);
  EXPECT_GE(MsSince(start), 50) << "nothing was left over to end this wait";

  EXPECT_TRUE(site.server.Wake());
  start = Clock::now();
  EXPECT_EQ(site.server.Poll(5000), 0);
  EXPECT_LT(MsSince(start), 1000) << "a later call works like the first";
}

TEST(TcpServerWake, StillServesWhatHasArrived) {
  TwoUnits site;
  TcpTransport client = site.Connect();
  EXPECT_TRUE(PollUntil(site.server, [&] { return site.server.Clients() == 1; }));
  EXPECT_EQ(client.Write(ReadRequest(1, 0, 1, 2)), 12);
  std::this_thread::sleep_for(std::chrono::milliseconds(20));  // so that the request is there before the wake-up
  EXPECT_TRUE(site.server.Wake());
  EXPECT_EQ(site.server.Poll(5000), 1);
  EXPECT_EQ(ReadSome(client, 2000), OneRegister(1, 2, 0x2222));
}

TEST(TcpServerWake, WorksWhileTheServerListens) {
  Registers model;
  TcpServer server(model, 1);
  EXPECT_FALSE(server.CanWake());
  EXPECT_FALSE(server.Wake()) << "it has never listened: there is nothing to wake";
  ASSERT_TRUE(server.Listen("127.0.0.1", 0));
  EXPECT_TRUE(server.CanWake());
  EXPECT_TRUE(server.Wake());

  // A closed server holds nothing to be woken with, and what woke it before is forgotten
  server.Close();
  EXPECT_FALSE(server.CanWake());
  EXPECT_FALSE(server.Wake());
  ASSERT_TRUE(server.Listen("127.0.0.1", 0));
  EXPECT_TRUE(server.CanWake());
  auto start = Clock::now();
  EXPECT_EQ(server.Poll(60), 0);
  EXPECT_GE(MsSince(start), 50) << "the wake-up from before it was closed does not end this wait";

  EXPECT_TRUE(server.Wake());
  start = Clock::now();
  EXPECT_EQ(server.Poll(5000), 0);
  EXPECT_LT(MsSince(start), 1000) << "and it is woken as before";
}

TEST(TcpServerSendFunction, SeesEveryFrameBeforeItIsSentAndMayChangeOrDropIt) {
  struct Meddler {
    static void Send(void *meddler, const TcpClient &client, core::ByteSpan frame, size_t &size) {
      Meddler &self = *static_cast<Meddler *>(meddler);
      self.seen.emplace_back(frame.data(), frame.data() + size);
      self.clients.push_back(client.id);
      self.room = frame.size();
      switch (self.what) {
        case 1:
          frame[size - 1] ^= 0xFF;  // damage the last byte
          break;
        case 2:
          size = 0;  // send nothing
          break;
        case 3:
          frame[size] = 0xEE;  // one byte too many
          ++size;
          break;
        default:
          break;
      }
    }
    /** @brief What it does to the frames from now on. */
    void Do(int next) { what = next; }
    static void Trace(void *meddler, const core::TraceEvent &event) {
      if (event.kind == core::TraceKind::kSent) {
        static_cast<Meddler *>(meddler)->traced.emplace_back(event.bytes.begin(), event.bytes.end());
      }
    }
    int what{0};
    size_t room{0};
    std::vector<Bytes> seen;
    std::vector<uint32_t> clients;
    std::vector<Bytes> traced;
  };
  TwoUnits site;
  Meddler meddler;
  site.server.SetOnSend(&Meddler::Send, &meddler);
  site.server.SetTrace(&Meddler::Trace, &meddler);
  TcpTransport client = site.Connect();

  const Bytes honest = OneRegister(1, 2, 0x2222);
  EXPECT_EQ(AskServer(site.server, client, ReadRequest(1, 0, 1, 2)), honest);
  EXPECT_EQ(meddler.room, kMaxTcpServerFrame);

  meddler.Do(1);
  Bytes damaged = honest;
  damaged.back() ^= 0xFF;
  EXPECT_EQ(AskServer(site.server, client, ReadRequest(1, 0, 1, 2)), damaged);

  meddler.Do(2);
  EXPECT_TRUE(IsNotAnswered(site.server, client, ReadRequest(1, 0, 1, 2)));

  meddler.Do(3);
  Bytes longer = honest;
  longer.push_back(0xEE);
  EXPECT_EQ(AskServer(site.server, client, ReadRequest(1, 0, 1, 2)), longer);

  // It was shown what the server made, each time, and the trace shows what went out
  EXPECT_EQ(meddler.seen, (std::vector<Bytes>{honest, honest, honest, honest}));
  EXPECT_EQ(meddler.clients, (std::vector<uint32_t>{1, 1, 1, 1}));
  EXPECT_EQ(meddler.traced, (std::vector<Bytes>{honest, damaged, longer}));
  EXPECT_EQ(site.server.Counters().replies, 4U) << "the counters count what the server made";

  // Replies that are given later pass through it as well
  meddler.Do(1);
  Watcher watcher;
  watcher.decide = [](const TcpRequest & /*request*/) { return core::RequestDecision::Later(); };
  site.server.SetOnRequest(&Watcher::Ask, &watcher);
  EXPECT_EQ(client.Write(ReadRequest(1, 0, 1, 2)), 12);
  EXPECT_TRUE(PollUntil(site.server, [&] { return site.server.Counters().deferred == 1; }));
  EXPECT_TRUE(site.server.Reply(watcher.ids[0], Bytes{0x03, 2, 0x22, 0x22}));
  EXPECT_EQ(ReadSome(client, 2000), damaged);

  site.server.SetOnRequest(nullptr);
  site.server.SetOnSend(nullptr);
  EXPECT_EQ(AskServer(site.server, client, ReadRequest(1, 0, 1, 2)), honest);
}

TEST(TcpServerSendFunction, CanDisconnectTheClientInsteadOfAnswering) {
  TwoUnits site;
  Watcher watcher;
  site.server.SetOnDisconnect(&Watcher::Gone, &watcher);
  site.server.SetOnSend(
      [](void *server, const TcpClient &client, core::ByteSpan /*frame*/, size_t &size) {
        EXPECT_TRUE(static_cast<TcpServer *>(server)->Disconnect(client.id));
        size = 0;
      },
      &site.server);
  TcpTransport client = site.Connect();
  EXPECT_EQ(client.Write(ReadRequest(1, 0, 1, 2)), 12);
  EXPECT_TRUE(PollUntil(site.server, [&] { return watcher.gone.size() == 1; }));
  EXPECT_EQ(watcher.gone[0], std::make_pair(uint32_t{1}, TcpDisconnect::kByServer));
  std::array<uint8_t, 16> piece{};
  EXPECT_LT(client.Read(core::ByteSpan(piece.data(), piece.size()), 2000), 0);
}

TEST(TcpServerClients, AServerThatIsDestroyedTellsNothing) {
  Watcher watcher;
  TcpTransport client;
  {
    TwoUnits site;
    watcher.Watch(site.server);
    client = site.Connect();
    EXPECT_EQ(AskServer(site.server, client, ReadRequest(1, 0, 1, 1)), OneRegister(1, 1, 0x1111));
  }
  EXPECT_TRUE(watcher.gone.empty());
  std::array<uint8_t, 16> piece{};
  EXPECT_LT(client.Read(core::ByteSpan(piece.data(), piece.size()), 2000), 0) << "but its clients are disconnected";
}

// --- RTU over TCP
// -----------------------------------------------------------------------------------------------------

namespace {

/** @brief An RTU frame: the unit id, the PDU, and the CRC that ends it. */
Bytes RtuFrame(uint8_t unit, const Bytes &pdu) {
  Bytes frame{unit};
  frame.insert(frame.end(), pdu.begin(), pdu.end());
  const uint16_t crc = core::Crc16(core::ByteView(frame.data(), frame.size()));
  frame.push_back(static_cast<uint8_t>(crc & 0xFF));
  frame.push_back(static_cast<uint8_t>(crc >> 8));
  return frame;
}

/** @brief "Read one holding register from address 0", and the answer of a unit whose register holds `value`. */
Bytes RtuRead(uint8_t unit) {
  return RtuFrame(unit, {0x03, 0, 0, 0, 1});
}
Bytes RtuOneRegister(uint8_t unit, uint16_t value) {
  return RtuFrame(unit, {0x03, 2, static_cast<uint8_t>(value >> 8), static_cast<uint8_t>(value)});
}

/** @brief A pump and a tank behind one address, as units 1 and 2, speaking RTU over TCP. */
struct TwoRtuUnits {
  TwoRtuUnits() {
    server.SetFraming(TcpFraming::kRtu);
    EXPECT_TRUE(server.AddUnit(1, pump));
    EXPECT_TRUE(server.AddUnit(2, tank));
    EXPECT_TRUE(server.Listen("127.0.0.1", 0));
  }
  [[nodiscard]] TcpTransport Connect() const { return TcpTransport::Connect("127.0.0.1", server.Port(), 5000); }

  Registers pump{0x1111};
  Registers tank{0x2222};
  TcpServer server;
};

/** @brief Serve until `size` bytes have come back, or for 10 s. */
Bytes Collect(TcpServer &server, TcpTransport &transport, size_t size) {
  Bytes response;
  (void)PollUntil(server, [&] {
    const Bytes piece = ReadSome(transport, 0);
    response.insert(response.end(), piece.begin(), piece.end());
    return response.size() >= size;
  });
  return response;
}

}  // namespace

TEST(TcpServerRtu, SpeaksModbusTcpUnlessToldOtherwise) {
  TcpServer server;
  EXPECT_EQ(server.GetFraming(), TcpFraming::kMbap);
  server.SetFraming(TcpFraming::kRtu);
  EXPECT_EQ(server.GetFraming(), TcpFraming::kRtu);
}

TEST(TcpServerRtu, ServesAnRtuMasterOverTcp) {
  TcpSlave slave(7);
  slave.AddHoldingRegisters({0, 200});
  TcpServer server(slave);
  server.SetFraming(TcpFraming::kRtu);
  ASSERT_TRUE(server.Listen("127.0.0.1", 0));

  std::atomic<bool> finished{false};
  bool written = false;
  std::vector<uint16_t> read;
  Status unmapped = Status::kOk;
  std::thread client([&] {
    TcpTransport transport = TcpTransport::Connect("127.0.0.1", server.Port(), 5000);
    RtuMaster master(transport);
    const std::vector<uint16_t> values_to_write{111, 222, 333};
    written = static_cast<bool>(master.WriteMultipleRegisters(7, 10, values_to_write));
    const auto values = master.ReadHoldingRegisters(7, 10, 3);
    if (values) {
      read = *values;
    }
    unmapped = master.ReadHoldingRegisters(7, 5000, 1).status();
    finished = true;
  });
  EXPECT_TRUE(PollUntil(server, [&] { return finished.load(); }));
  client.join();
  EXPECT_TRUE(written);
  EXPECT_EQ(read, (std::vector<uint16_t>{111, 222, 333}));
  EXPECT_EQ(unmapped, Status::kException);
  EXPECT_EQ(slave.GetHoldingRegister(11), 222);

  const core::ServerCounters counters = server.Counters();
  EXPECT_EQ(counters.requests, 3U);
  EXPECT_EQ(counters.replies, 3U);
  EXPECT_EQ(counters.exceptions, 1U);
  EXPECT_EQ(counters.bad_frames, 0U);
}

TEST(TcpServerRtu, EachUnitAnswersToItsOwnIdAndNobodyToAnother) {
  TwoRtuUnits site;
  TcpTransport client = site.Connect();
  EXPECT_EQ(AskServer(site.server, client, RtuRead(1)), RtuOneRegister(1, 0x1111));
  EXPECT_EQ(AskServer(site.server, client, RtuRead(2)), RtuOneRegister(2, 0x2222));

  // Unit 3 is not here, and 255 means nothing on a line: no answer, and the next request is served as usual
  for (const uint8_t unit : {uint8_t{3}, uint8_t{255}}) {
    const uint32_t ignored = site.server.Counters().ignored;
    EXPECT_EQ(client.Write(RtuRead(unit)), 8);
    EXPECT_TRUE(PollUntil(site.server, [&] { return site.server.Counters().ignored == ignored + 1; }));
    EXPECT_TRUE(ReadSome(client, 0).empty());
  }
  EXPECT_EQ(AskServer(site.server, client, RtuRead(2)), RtuOneRegister(2, 0x2222));
}

TEST(TcpServerRtu, ABroadcastIsCarriedOutByEveryUnitAndAnsweredByNone) {
  TwoRtuUnits site;
  TcpTransport client = site.Connect();
  const Bytes write = RtuFrame(0, {0x06, 0, 5, 0x12, 0x34});
  EXPECT_EQ(client.Write(write), static_cast<int>(write.size()));
  EXPECT_TRUE(PollUntil(site.server, [&] { return site.server.Counters().broadcasts == 1; }));
  EXPECT_TRUE(ReadSome(client, 0).empty());
  EXPECT_EQ(site.pump.values[5], 0x1234);
  EXPECT_EQ(site.tank.values[5], 0x1234);
}

TEST(TcpServerRtu, FramesAreFoundHoweverTheBytesArrive) {
  TwoRtuUnits site;
  TcpTransport client = site.Connect();

  // Two requests in one piece
  Bytes both = RtuRead(1);
  const Bytes second = RtuRead(2);
  both.insert(both.end(), second.begin(), second.end());
  EXPECT_EQ(client.Write(both), static_cast<int>(both.size()));
  Bytes expected = RtuOneRegister(1, 0x1111);
  const Bytes second_reply = RtuOneRegister(2, 0x2222);
  expected.insert(expected.end(), second_reply.begin(), second_reply.end());
  EXPECT_EQ(Collect(site.server, client, expected.size()), expected);

  // One request in three pieces, with the server looking in between
  const Bytes request = RtuRead(2);
  EXPECT_EQ(client.Write(Bytes(request.begin(), request.begin() + 1)), 1);
  for (int i = 0; i < 5; ++i) {
    (void)site.server.Poll(10);
  }
  EXPECT_EQ(client.Write(Bytes(request.begin() + 1, request.begin() + 5)), 4);
  for (int i = 0; i < 5; ++i) {
    (void)site.server.Poll(10);
  }
  EXPECT_TRUE(ReadSome(client, 0).empty());
  EXPECT_EQ(AskServer(site.server, client, Bytes(request.begin() + 5, request.end())), second_reply);
}

TEST(TcpServerRtu, WhatIsNotAFrameIsSkippedAndNoReasonToDisconnect) {
  TwoRtuUnits site;
  Watcher watcher;
  watcher.Watch(site.server);
  TcpTransport client = site.Connect();

  // A request whose CRC is wrong, then a good one
  Bytes damaged = RtuRead(1);
  damaged.back() ^= 0xFF;
  const Bytes good = RtuRead(2);
  damaged.insert(damaged.end(), good.begin(), good.end());
  EXPECT_EQ(AskServer(site.server, client, damaged), RtuOneRegister(2, 0x2222));
  EXPECT_GE(site.server.Counters().bad_frames, 1U);
  EXPECT_EQ(site.server.Counters().requests, 1U);

  // What a Modbus TCP master would send is not RTU either, and the connection stays
  EXPECT_EQ(client.Write(ReadRequest(1, 0, 1, 1)), 12);
  for (int i = 0; i < 10; ++i) {
    (void)site.server.Poll(10);
  }
  EXPECT_EQ(site.server.Clients(), 1U);
  EXPECT_TRUE(watcher.gone.empty());
  EXPECT_EQ(site.server.Stats().not_modbus, 0U);
}

TEST(TcpServerRtu, TheRequestFunctionIsToldWithoutATransactionIdAndCanAnswerLater) {
  TwoRtuUnits site;
  Watcher watcher;
  watcher.Watch(site.server);
  watcher.decide = [](const TcpRequest &) { return core::RequestDecision::Later(); };
  TcpTransport client = site.Connect();

  EXPECT_EQ(client.Write(RtuRead(2)), 8);
  EXPECT_TRUE(PollUntil(site.server, [&] { return watcher.requests.size() == 1; }));
  EXPECT_TRUE(ReadSome(client, 0).empty());
  EXPECT_EQ(watcher.requests[0].unit_id, 2);
  EXPECT_EQ(watcher.requests[0].transaction_id, 0);
  EXPECT_EQ(watcher.requests[0].function_code, 0x03);
  EXPECT_TRUE(watcher.requests[0].known);

  const Bytes pdu{0x03, 2, 0xAB, 0xCD};
  EXPECT_TRUE(site.server.Reply(watcher.ids[0], core::ByteView(pdu.data(), pdu.size())));
  EXPECT_EQ(Collect(site.server, client, 7), RtuOneRegister(2, 0xABCD));

  // And an exception, as a line carries it
  watcher.decide = [](const TcpRequest &) { return core::RequestDecision::Refuse(ExceptionCode::kServerDeviceBusy); };
  EXPECT_EQ(AskServer(site.server, client, RtuRead(1)), RtuFrame(1, {0x83, 0x06}));
}

TEST(TcpServerRtu, TheTraceShowsTheFramesAsTheyTravel) {
  TwoRtuUnits site;
  struct Seen {
    Bytes received;
    Bytes sent;
  } seen;
  site.server.SetTrace(
      [](void *context, const core::TraceEvent &event) {
        auto &into = *static_cast<Seen *>(context);
        Bytes &bytes = event.kind == core::TraceKind::kSent ? into.sent : into.received;
        bytes.insert(bytes.end(), event.bytes.begin(), event.bytes.end());
      },
      &seen);
  TcpTransport client = site.Connect();
  EXPECT_EQ(AskServer(site.server, client, RtuRead(1)), RtuOneRegister(1, 0x1111));
  EXPECT_EQ(seen.received, RtuRead(1));
  EXPECT_EQ(seen.sent, RtuOneRegister(1, 0x1111));
}

// --- ASCII over TCP
// ---------------------------------------------------------------------------------------------------

namespace {

/** @brief An ASCII frame: a colon, the unit id, the PDU and their LRC as hexadecimal text, CR LF. */
Bytes AsciiFrame(uint8_t unit, const Bytes &pdu) {
  std::array<uint8_t, core::AsciiFraming::kMaxAduSize> frame{};
  const size_t size = core::AsciiFraming::Encode(core::Adu(unit, 0, core::ByteView(pdu.data(), pdu.size())), frame);
  return {frame.begin(), frame.begin() + static_cast<std::ptrdiff_t>(size)};
}

Bytes Text(const char *text) {
  return {text, text + std::strlen(text)};
}

Bytes AsciiRead(uint8_t unit) {
  return AsciiFrame(unit, {0x03, 0, 0, 0, 1});
}
Bytes AsciiOneRegister(uint8_t unit, uint16_t value) {
  return AsciiFrame(unit, {0x03, 2, static_cast<uint8_t>(value >> 8), static_cast<uint8_t>(value)});
}

/** @brief A pump and a tank behind one address, as units 1 and 2, speaking ASCII over TCP. */
struct TwoAsciiUnits {
  TwoAsciiUnits() {
    server.SetFraming(TcpFraming::kAscii);
    EXPECT_TRUE(server.AddUnit(1, pump));
    EXPECT_TRUE(server.AddUnit(2, tank));
    EXPECT_TRUE(server.Listen("127.0.0.1", 0));
  }
  [[nodiscard]] TcpTransport Connect() const { return TcpTransport::Connect("127.0.0.1", server.Port(), 5000); }

  Registers pump{0x1111};
  Registers tank{0x2222};
  TcpServer server;
};

}  // namespace

TEST(TcpServerAscii, ServesAnAsciiMasterOverTcp) {
  TcpSlave slave(7);
  slave.AddHoldingRegisters({0, 200});
  TcpServer server(slave);
  server.SetFraming(TcpFraming::kAscii);
  EXPECT_EQ(server.GetFraming(), TcpFraming::kAscii);
  ASSERT_TRUE(server.Listen("127.0.0.1", 0));

  std::atomic<bool> finished{false};
  bool written = false;
  std::vector<uint16_t> read;
  size_t most = 0;
  Status unmapped = Status::kOk;
  std::thread client([&] {
    TcpTransport transport = TcpTransport::Connect("127.0.0.1", server.Port(), 5000);
    AsciiMaster master(transport);
    const std::vector<uint16_t> values_to_write{111, 222, 333};
    written = static_cast<bool>(master.WriteMultipleRegisters(7, 10, values_to_write));
    const auto values = master.ReadHoldingRegisters(7, 10, 3);
    if (values) {
      read = *values;
    }
    // The longest reply there is: 125 registers, 513 characters
    const auto all = master.ReadHoldingRegisters(7, 0, 125);
    most = all ? all->size() : 0;
    unmapped = master.ReadHoldingRegisters(7, 5000, 1).status();
    finished = true;
  });
  EXPECT_TRUE(PollUntil(server, [&] { return finished.load(); }));
  client.join();
  EXPECT_TRUE(written);
  EXPECT_EQ(read, (std::vector<uint16_t>{111, 222, 333}));
  EXPECT_EQ(most, 125U);
  EXPECT_EQ(unmapped, Status::kException);
  EXPECT_EQ(slave.GetHoldingRegister(11), 222);

  const core::ServerCounters counters = server.Counters();
  EXPECT_EQ(counters.requests, 4U);
  EXPECT_EQ(counters.replies, 4U);
  EXPECT_EQ(counters.exceptions, 1U);
  EXPECT_EQ(counters.bad_frames, 0U);
}

TEST(TcpServerAscii, FramesAreTextWithAColonAndAnLrc) {
  TwoAsciiUnits site;
  TcpTransport client = site.Connect();
  EXPECT_EQ(AsciiRead(1), Text(":010300000001FB\r\n"));
  EXPECT_EQ(Collect(site.server, client, 0), Bytes{});
  EXPECT_EQ(client.Write(Text(":010300000001FB\r\n")), 17);
  EXPECT_EQ(Collect(site.server, client, 15), Text(":0103021111D8\r\n"));
  // Small letters are digits too
  EXPECT_EQ(client.Write(Text(":010300000001fb\r\n")), 17);
  EXPECT_EQ(Collect(site.server, client, 15), Text(":0103021111D8\r\n"));
}

TEST(TcpServerAscii, EachUnitAnswersToItsOwnIdAndABroadcastIsAnsweredByNone) {
  TwoAsciiUnits site;
  TcpTransport client = site.Connect();
  EXPECT_EQ(Collect(site.server, client, 0), Bytes{});
  EXPECT_EQ(client.Write(AsciiRead(2)), 17);
  EXPECT_EQ(Collect(site.server, client, 15), AsciiOneRegister(2, 0x2222));

  const uint32_t ignored = site.server.Counters().ignored;
  EXPECT_EQ(client.Write(AsciiRead(3)), 17);
  EXPECT_TRUE(PollUntil(site.server, [&] { return site.server.Counters().ignored == ignored + 1; }));
  EXPECT_TRUE(ReadSome(client, 0).empty());

  const Bytes write = AsciiFrame(0, {0x06, 0, 5, 0x12, 0x34});
  EXPECT_EQ(client.Write(write), static_cast<int>(write.size()));
  EXPECT_TRUE(PollUntil(site.server, [&] { return site.server.Counters().broadcasts == 1; }));
  EXPECT_TRUE(ReadSome(client, 0).empty());
  EXPECT_EQ(site.pump.values[5], 0x1234);
  EXPECT_EQ(site.tank.values[5], 0x1234);
}

TEST(TcpServerAscii, FramesAreFoundHoweverTheBytesArriveAndWhateverLiesBetweenThem) {
  TwoAsciiUnits site;
  Watcher watcher;
  watcher.Watch(site.server);
  TcpTransport client = site.Connect();

  // Two requests in one piece, with what is no frame before, between and after them
  Bytes both = Text("noise\r\n");
  const Bytes first = AsciiRead(1);
  const Bytes second = AsciiRead(2);
  both.insert(both.end(), first.begin(), first.end());
  both.insert(both.end(), {0x00, 0xFF, 'x'});
  both.insert(both.end(), second.begin(), second.end());
  both.push_back('\n');
  EXPECT_EQ(client.Write(both), static_cast<int>(both.size()));
  Bytes expected = AsciiOneRegister(1, 0x1111);
  const Bytes second_reply = AsciiOneRegister(2, 0x2222);
  expected.insert(expected.end(), second_reply.begin(), second_reply.end());
  EXPECT_EQ(Collect(site.server, client, expected.size()), expected);

  // One request in three pieces, with the server looking in between
  EXPECT_EQ(client.Write(Bytes(second.begin(), second.begin() + 1)), 1);
  for (int i = 0; i < 5; ++i) {
    (void)site.server.Poll(10);
  }
  EXPECT_EQ(client.Write(Bytes(second.begin() + 1, second.begin() + 9)), 8);
  for (int i = 0; i < 5; ++i) {
    (void)site.server.Poll(10);
  }
  EXPECT_TRUE(ReadSome(client, 0).empty());
  EXPECT_EQ(client.Write(Bytes(second.begin() + 9, second.end())), 8);
  EXPECT_EQ(Collect(site.server, client, second_reply.size()), second_reply);

  // A frame whose LRC is wrong is dropped, a frame that is cut off by the next one too, and neither is a reason
  // to disconnect; nor is what a Modbus TCP master would send
  Bytes damaged = Text(":010300000001FC\r\n:0103000000");
  damaged.insert(damaged.end(), second.begin(), second.end());
  const uint32_t bad = site.server.Counters().bad_frames;
  EXPECT_EQ(client.Write(damaged), static_cast<int>(damaged.size()));
  EXPECT_EQ(Collect(site.server, client, second_reply.size()), second_reply);
  EXPECT_EQ(site.server.Counters().bad_frames, bad + 2);
  EXPECT_EQ(client.Write(ReadRequest(1, 0, 1, 1)), 12);
  for (int i = 0; i < 10; ++i) {
    (void)site.server.Poll(10);
  }
  EXPECT_EQ(site.server.Clients(), 1U);
  EXPECT_TRUE(watcher.gone.empty());
  EXPECT_EQ(site.server.Stats().not_modbus, 0U);
}

TEST(TcpServerAscii, TheRequestFunctionCanAnswerLaterAndTheSendFunctionSeesTheText) {
  TwoAsciiUnits site;
  Watcher watcher;
  watcher.Watch(site.server);
  watcher.decide = [](const TcpRequest &) { return core::RequestDecision::Later(); };
  struct Sent {
    Bytes last;
    size_t room = 0;
  } sent;
  site.server.SetOnSend(
      [](void *context, const TcpClient &, core::ByteSpan frame, size_t &size) {
        auto &into = *static_cast<Sent *>(context);
        into.last.assign(frame.begin(), frame.begin() + static_cast<std::ptrdiff_t>(size));
        into.room = frame.size();
      },
      &sent);
  TcpTransport client = site.Connect();

  EXPECT_EQ(client.Write(AsciiRead(2)), 17);
  EXPECT_TRUE(PollUntil(site.server, [&] { return watcher.requests.size() == 1; }));
  EXPECT_TRUE(ReadSome(client, 0).empty());
  EXPECT_EQ(watcher.requests[0].unit_id, 2);
  EXPECT_EQ(watcher.requests[0].transaction_id, 0);
  EXPECT_EQ(watcher.requests[0].function_code, 0x03);

  const Bytes pdu{0x03, 2, 0xAB, 0xCD};
  EXPECT_TRUE(site.server.Reply(watcher.ids[0], core::ByteView(pdu.data(), pdu.size())));
  EXPECT_EQ(Collect(site.server, client, 15), AsciiOneRegister(2, 0xABCD));
  EXPECT_EQ(sent.last, AsciiOneRegister(2, 0xABCD));
  EXPECT_EQ(sent.room, kMaxTcpServerFrame);

  watcher.decide = [](const TcpRequest &) { return core::RequestDecision::Refuse(ExceptionCode::kServerDeviceBusy); };
  EXPECT_EQ(client.Write(AsciiRead(1)), 17);
  EXPECT_EQ(Collect(site.server, client, 11), AsciiFrame(1, {0x83, 0x06}));
}
