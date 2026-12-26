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
#include <cstdint>
#include <gtest/gtest.h>
#include <string>
#include <thread>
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
      [](void *context, const char *address, uint16_t port) {
        Door &self = *static_cast<Door *>(context);
        self.address = address;
        self.port = port;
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
