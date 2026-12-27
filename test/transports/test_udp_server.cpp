// UdpServer: one thread answering Modbus over UDP, against real sockets on this machine
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <gtest/gtest.h>
#include <string>
#include <thread>
#include <vector>
#include "super_modbus/super_modbus.hpp"
#include "super_modbus/transports/udp_server.hpp"
#include "super_modbus/transports/udp_transport.hpp"

using namespace supermb;  // NOLINT(google-build-using-namespace)
using core::Status;

namespace {

using Bytes = std::vector<uint8_t>;
using Clock = std::chrono::steady_clock;

int64_t MsSince(Clock::time_point start) {
  return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count();
}

/** @brief Holding registers 0 to 99, the first with a value that tells the units apart. */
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
      const UdpClient *client = server->CurrentClient();
      written_from = client != nullptr ? client->port : 0;
    }
    return ExceptionCode::kNone;
  }

  std::array<uint16_t, 100> values{};
  const UdpServer *server{nullptr};  // if set: asked who is writing
  uint16_t written_from{0};
};

/** @brief A pump and a tank behind one port, as units 1 and 2. */
struct TwoUnits {
  TwoUnits() {
    EXPECT_TRUE(server.AddUnit(1, pump));
    EXPECT_TRUE(server.AddUnit(2, tank));
    EXPECT_TRUE(server.Bind("127.0.0.1", 0));
  }
  [[nodiscard]] UdpTransport Connect() const { return UdpTransport::Connect("127.0.0.1", server.Port()); }

  Registers pump{0x1111};
  Registers tank{0x2222};
  UdpServer server;
};

/** @brief Serve until `finished` says so, for 10 s at most. */
template <typename Finished>
bool PollUntil(UdpServer &server, Finished finished) {
  const auto start = Clock::now();
  while (!finished()) {
    if (MsSince(start) > 10000) {
      return false;
    }
    (void)server.Poll(10);
  }
  return true;
}

Bytes ReadDatagram(UdpTransport &transport, uint32_t wait_ms) {
  std::array<uint8_t, 600> piece{};
  const int n = transport.Read(core::ByteSpan(piece.data(), piece.size()), wait_ms);
  return n > 0 ? Bytes(piece.begin(), piece.begin() + n) : Bytes();
}

/** @brief Send one datagram and serve until an answer is there; empty if none comes in 10 s. */
Bytes Ask(UdpServer &server, UdpTransport &transport, const Bytes &request) {
  EXPECT_EQ(transport.Write(core::ByteView(request.data(), request.size())), static_cast<int>(request.size()));
  Bytes response;
  (void)PollUntil(server, [&] {
    response = ReadDatagram(transport, 0);
    return !response.empty();
  });
  return response;
}

/** @brief Send a datagram that gets no answer, and serve until the server has looked at it. */
void Tell(UdpServer &server, UdpTransport &transport, const Bytes &datagram) {
  const uint64_t before = server.Stats().datagrams;
  EXPECT_EQ(transport.Write(core::ByteView(datagram.data(), datagram.size())), static_cast<int>(datagram.size()));
  EXPECT_TRUE(PollUntil(server, [&] { return server.Stats().datagrams == before + 1; }));
  EXPECT_TRUE(ReadDatagram(transport, 0).empty());
}

/** @brief The Modbus TCP frame "read one holding register from address 0", and the answer that holds `value`. */
Bytes ReadRequest(uint16_t transaction, uint8_t unit) {
  return Bytes{
      static_cast<uint8_t>(transaction >> 8), static_cast<uint8_t>(transaction), 0, 0, 0, 6, unit, 0x03, 0, 0, 0, 1};
}
Bytes OneRegister(uint16_t transaction, uint8_t unit, uint16_t value) {
  return Bytes{static_cast<uint8_t>(transaction >> 8), static_cast<uint8_t>(transaction), 0, 0, 0, 5, unit, 0x03, 2,
               static_cast<uint8_t>(value >> 8),       static_cast<uint8_t>(value)};
}

}  // namespace

TEST(UdpServer, ServesTheRegistersOfASlave) {
  TcpSlave slave(1);
  slave.AddHoldingRegisters({0, 200});
  UdpServer server(slave);
  EXPECT_FALSE(server.IsOpen());
  EXPECT_EQ(server.Poll(0), -1) << "not open yet";
  ASSERT_TRUE(server.Bind("127.0.0.1", 0));
  ASSERT_TRUE(server.IsOpen());
  ASSERT_NE(server.Port(), 0);
  EXPECT_EQ(server.Units(), 1U);

  std::atomic<bool> finished{false};
  bool written = false;
  std::vector<uint16_t> read;
  Status unmapped = Status::kOk;
  std::thread client([&] {
    UdpTransport transport = UdpTransport::Connect("127.0.0.1", server.Port());
    TcpMaster master(transport);
    master.SetTimeout(5000);
    const std::vector<uint16_t> values_to_write{111, 222, 333};
    written = static_cast<bool>(master.WriteMultipleRegisters(1, 10, values_to_write));
    const auto values = master.ReadHoldingRegisters(1, 10, 3);
    if (values) {
      read = *values;
    }
    unmapped = master.ReadHoldingRegisters(1, 5000, 1).status();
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
  EXPECT_EQ(server.Stats().datagrams, 3U);
  EXPECT_EQ(server.Stats().unsent, 0U);

  server.ResetCounters();
  EXPECT_EQ(server.Counters().requests, 0U);
  EXPECT_EQ(server.Stats().datagrams, 0U);

  server.Close();
  EXPECT_FALSE(server.IsOpen());
  EXPECT_EQ(server.Port(), 0);
  EXPECT_EQ(server.Poll(0), -1);
}

TEST(UdpServer, DoesNotOpenWhereItCannot) {
  UdpServer server;
  EXPECT_FALSE(server.Bind("not an address", 0));
  EXPECT_FALSE(server.IsOpen());

  TwoUnits taken;
  EXPECT_FALSE(server.Bind("127.0.0.1", taken.server.Port())) << "the port is in use";
  EXPECT_FALSE(server.IsOpen());
  EXPECT_TRUE(server.Bind("127.0.0.1", 0));
  EXPECT_TRUE(server.Bind("127.0.0.1", 0)) << "binding again closes the port it had";
}

TEST(UdpServer, ASingleUnitAlsoAnswersAsTheDeviceAtThisAddress) {
  Registers registers(0x4242);
  UdpServer server(registers, 5);
  ASSERT_TRUE(server.Bind("127.0.0.1", 0));
  UdpTransport client = UdpTransport::Connect("127.0.0.1", server.Port());
  EXPECT_EQ(Ask(server, client, ReadRequest(1, 5)), OneRegister(1, 5, 0x4242));
  EXPECT_EQ(Ask(server, client, ReadRequest(2, 0)), OneRegister(2, 0, 0x4242));
  EXPECT_EQ(Ask(server, client, ReadRequest(3, 255)), OneRegister(3, 255, 0x4242));
  Tell(server, client, ReadRequest(4, 9));
  EXPECT_EQ(server.Counters().ignored, 1U);

  server.SetAcceptAnyUnitId(true);
  EXPECT_EQ(Ask(server, client, ReadRequest(5, 9)), OneRegister(5, 9, 0x4242));
}

TEST(UdpServer, EachUnitAnswersToItsOwnId) {
  TwoUnits site;
  EXPECT_EQ(site.server.Units(), 2U);
  UdpTransport client = site.Connect();
  EXPECT_EQ(Ask(site.server, client, ReadRequest(1, 1)), OneRegister(1, 1, 0x1111));
  EXPECT_EQ(Ask(site.server, client, ReadRequest(2, 2)), OneRegister(2, 2, 0x2222));

  // With several units nobody is "the device at this address", and a unit that is not here does not answer
  Tell(site.server, client, ReadRequest(3, 0));
  Tell(site.server, client, ReadRequest(4, 255));
  Tell(site.server, client, ReadRequest(5, 3));
  EXPECT_EQ(site.server.Counters().ignored, 3U);

  EXPECT_FALSE(site.server.AddUnit(2, site.pump)) << "unit 2 is there already";
  Registers more(0x3333);
  EXPECT_TRUE(site.server.AddUnit(3, more));
  EXPECT_EQ(Ask(site.server, client, ReadRequest(6, 3)), OneRegister(6, 3, 0x3333));
  EXPECT_TRUE(site.server.RemoveUnit(3));
  EXPECT_FALSE(site.server.RemoveUnit(3));
  Tell(site.server, client, ReadRequest(7, 3));

  TcpSlave slave(9);
  slave.AddHoldingRegisters({0, 10});
  EXPECT_TRUE(slave.SetHoldingRegister(0, 0x9999));
  EXPECT_TRUE(site.server.AddUnit(slave));
  EXPECT_EQ(Ask(site.server, client, ReadRequest(8, 9)), OneRegister(8, 9, 0x9999));
}

TEST(UdpServer, EveryClientGetsItsOwnAnswers) {
  TwoUnits site;
  UdpTransport first = site.Connect();
  UdpTransport second = site.Connect();
  ASSERT_NE(first.Port(), second.Port());

  // Both ask before the server looks: each answer goes back to where its request came from
  const Bytes from_first = ReadRequest(10, 1);
  const Bytes from_second = ReadRequest(20, 2);
  EXPECT_EQ(first.Write(core::ByteView(from_first.data(), from_first.size())), 12);
  EXPECT_EQ(second.Write(core::ByteView(from_second.data(), from_second.size())), 12);
  Bytes to_first;
  Bytes to_second;
  EXPECT_TRUE(PollUntil(site.server, [&] {
    if (to_first.empty()) {
      to_first = ReadDatagram(first, 0);
    }
    if (to_second.empty()) {
      to_second = ReadDatagram(second, 0);
    }
    return !to_first.empty() && !to_second.empty();
  }));
  EXPECT_EQ(to_first, OneRegister(10, 1, 0x1111));
  EXPECT_EQ(to_second, OneRegister(20, 2, 0x2222));
}

TEST(UdpServer, SaysWhoIsAsking) {
  TwoUnits site;
  site.tank.server = &site.server;
  struct Seen {
    const UdpServer *server;
    std::vector<std::string> addresses;
    std::vector<uint16_t> ports;
    Bytes received;
    Bytes sent;
  } seen{&site.server, {}, {}, {}, {}};
  site.server.SetTrace(
      [](void *context, const core::TraceEvent &event) {
        auto &into = *static_cast<Seen *>(context);
        const UdpClient *client = into.server->CurrentClient();
        ASSERT_NE(client, nullptr);
        into.addresses.emplace_back(client->address);
        into.ports.push_back(client->port);
        Bytes &bytes = event.kind == core::TraceKind::kSent ? into.sent : into.received;
        bytes.insert(bytes.end(), event.bytes.begin(), event.bytes.end());
      },
      &seen);
  EXPECT_EQ(site.server.CurrentClient(), nullptr) << "nobody is asking right now";

  UdpTransport client = site.Connect();
  const Bytes write{0, 1, 0, 0, 0, 6, 2, 0x06, 0, 5, 0x12, 0x34};
  EXPECT_EQ(Ask(site.server, client, write), write);
  EXPECT_EQ(site.tank.values[5], 0x1234);
  EXPECT_EQ(site.tank.written_from, client.Port());
  ASSERT_EQ(seen.ports.size(), 2U) << "the datagram, and its answer";
  EXPECT_EQ(seen.addresses, (std::vector<std::string>{"127.0.0.1", "127.0.0.1"}));
  EXPECT_EQ(seen.ports, (std::vector<uint16_t>{client.Port(), client.Port()}));
  EXPECT_EQ(seen.received, write);
  EXPECT_EQ(seen.sent, write);
  EXPECT_EQ(site.server.CurrentClient(), nullptr);

  site.server.SetTrace(nullptr);
  EXPECT_EQ(Ask(site.server, client, ReadRequest(2, 1)), OneRegister(2, 1, 0x1111));
  EXPECT_EQ(seen.ports.size(), 2U) << "tracing is off";
}

TEST(UdpServer, ADatagramThatIsNotOneFrameIsNotAnswered) {
  TwoUnits site;
  UdpTransport client = site.Connect();

  // Not Modbus at all: the protocol id is not 0
  Tell(site.server, client, Bytes{0, 1, 0x12, 0x34, 0, 6, 1, 0x03, 0, 0, 0, 1});
  EXPECT_EQ(site.server.Counters().bad_frames, 1U);
  EXPECT_EQ(Ask(site.server, client, ReadRequest(2, 1)), OneRegister(2, 1, 0x1111)) << "the next one is served";

  // A frame cut short is not completed by the datagram after it
  const Bytes request = ReadRequest(3, 2);
  Tell(site.server, client, Bytes(request.begin(), request.begin() + 8));
  Tell(site.server, client, Bytes(request.begin() + 8, request.end()));
  EXPECT_EQ(Ask(site.server, client, ReadRequest(4, 2)), OneRegister(4, 2, 0x2222));

  // Of two frames in one datagram, the first is answered and the second is not looked at
  Bytes two = ReadRequest(5, 1);
  const Bytes second = ReadRequest(6, 2);
  two.insert(two.end(), second.begin(), second.end());
  EXPECT_EQ(Ask(site.server, client, two), OneRegister(5, 1, 0x1111));
  for (int i = 0; i < 5; ++i) {
    (void)site.server.Poll(10);
  }
  EXPECT_TRUE(ReadDatagram(client, 0).empty());

  // Longer than any Modbus frame, and empty
  Tell(site.server, client, Bytes(1000, 0x55));
  Tell(site.server, client, Bytes());
  EXPECT_EQ(Ask(site.server, client, ReadRequest(7, 1)), OneRegister(7, 1, 0x1111));
  EXPECT_EQ(site.server.Counters().requests, 4U);
}

TEST(UdpServer, AnAnswerNobodyWaitsForDoesNoHarm) {
  TwoUnits site;
  {
    UdpTransport leaving = site.Connect();
    const Bytes request = ReadRequest(1, 1);
    EXPECT_EQ(leaving.Write(core::ByteView(request.data(), request.size())), 12);
  }
  // The client has closed its socket: the answer goes nowhere, and the system may say so at the next call
  EXPECT_TRUE(PollUntil(site.server, [&] { return site.server.Counters().replies == 1; }));
  for (int i = 0; i < 5; ++i) {
    (void)site.server.Poll(10);
  }
  UdpTransport client = site.Connect();
  EXPECT_EQ(Ask(site.server, client, ReadRequest(2, 2)), OneRegister(2, 2, 0x2222));
  EXPECT_TRUE(site.server.IsOpen());
}

TEST(UdpServer, PollWaitsNoLongerThanAsked) {
  TwoUnits site;
  auto start = Clock::now();
  EXPECT_EQ(site.server.Poll(0), 0);
  EXPECT_LT(MsSince(start), 200);
  start = Clock::now();
  EXPECT_EQ(site.server.Poll(60), 0);
  EXPECT_GE(MsSince(start), 50);
}

TEST(UdpServerWake, EndsAWaitWithoutATimeLimit) {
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

TEST(UdpServerWake, BeforeAWaitEndsTheNextOneAndOnlyThatOne) {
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
}

TEST(UdpServerWake, StillServesWhatHasArrived) {
  TwoUnits site;
  UdpTransport client = site.Connect();
  const Bytes request = ReadRequest(1, 1);
  EXPECT_EQ(client.Write(core::ByteView(request.data(), request.size())), 12);
  EXPECT_TRUE(site.server.Wake());
  int served = 0;
  const auto start = Clock::now();
  while (served == 0 && MsSince(start) < 10000) {
    served = site.server.Poll(1000);
  }
  EXPECT_EQ(served, 1);
  EXPECT_EQ(ReadDatagram(client, 5000), OneRegister(1, 1, 0x1111));
}

TEST(UdpServerWake, WorksWhileTheServerIsOpen) {
  UdpServer server;
  EXPECT_FALSE(server.CanWake());
  EXPECT_FALSE(server.Wake()) << "it has never been opened: there is nothing to wake";
  ASSERT_TRUE(server.Bind("127.0.0.1", 0));
  EXPECT_TRUE(server.CanWake());
  EXPECT_TRUE(server.Wake());
  EXPECT_EQ(server.Poll(5000), 0);
  server.Close();
  EXPECT_FALSE(server.CanWake());
  EXPECT_FALSE(server.Wake());
}

namespace {

/** @brief Keeps what the request function was asked, and answers what `decide` says. */
struct Watcher {
  struct Request {
    std::string address;
    uint16_t port;
    uint8_t unit_id;
    uint16_t transaction_id;
    uint8_t function_code;
    Bytes pdu;
    bool known;
  };
  static core::RequestDecision Ask(void *watcher, const UdpRequest &request) {
    Watcher &self = *static_cast<Watcher *>(watcher);
    self.requests.push_back(Request{request.client.address, request.client.port, request.unit_id,
                                    request.transaction_id, request.function_code,
                                    Bytes(request.pdu.begin(), request.pdu.end()), request.known});
    self.ids.push_back(request.Id());
    return self.decide ? self.decide(request) : core::RequestDecision::Execute();
  }

  std::vector<Request> requests;
  std::vector<UdpRequestId> ids;
  std::function<core::RequestDecision(const UdpRequest &)> decide;
};

/** @brief The exception response to a request for function 3. */
Bytes Exception(uint16_t transaction, uint8_t unit, ExceptionCode code) {
  return Bytes{static_cast<uint8_t>(transaction >> 8),
               static_cast<uint8_t>(transaction),
               0,
               0,
               0,
               3,
               unit,
               0x83,
               static_cast<uint8_t>(code)};
}

}  // namespace

TEST(UdpServerRequests, TheFunctionIsAskedAboutEveryRequestAndDecides) {
  TwoUnits site;
  Watcher watcher;
  site.server.SetOnRequest(&Watcher::Ask, &watcher);
  UdpTransport client = site.Connect();

  // Nothing decided: carried out as if nobody had asked
  EXPECT_EQ(Ask(site.server, client, ReadRequest(7, 2)), OneRegister(7, 2, 0x2222));
  ASSERT_EQ(watcher.requests.size(), 1U);
  EXPECT_EQ(watcher.requests[0].address, "127.0.0.1");
  EXPECT_EQ(watcher.requests[0].port, client.Port());
  EXPECT_EQ(watcher.requests[0].unit_id, 2);
  EXPECT_EQ(watcher.requests[0].transaction_id, 7);
  EXPECT_EQ(watcher.requests[0].function_code, 3);
  EXPECT_EQ(watcher.requests[0].pdu, (Bytes{0x03, 0, 0, 0, 1}));
  EXPECT_TRUE(watcher.requests[0].known);

  // Refused, also for a unit that is not here
  watcher.decide = [](const UdpRequest &request) {
    return request.known ? core::RequestDecision::Refuse(ExceptionCode::kServerDeviceBusy)
                         : core::RequestDecision::Refuse(ExceptionCode::kGatewayPathUnavailable);
  };
  EXPECT_EQ(Ask(site.server, client, ReadRequest(8, 1)), Exception(8, 1, ExceptionCode::kServerDeviceBusy));
  EXPECT_EQ(Ask(site.server, client, ReadRequest(9, 77)), Exception(9, 77, ExceptionCode::kGatewayPathUnavailable));
  EXPECT_FALSE(watcher.requests[2].known);

  // Ignored: nothing is done and nothing is sent
  watcher.decide = [](const UdpRequest & /*request*/) { return core::RequestDecision::Ignore(); };
  Tell(site.server, client, Bytes{0, 10, 0, 0, 0, 6, 2, 0x06, 0, 5, 0x12, 0x34});
  EXPECT_EQ(site.tank.values[5], 0);
  EXPECT_EQ(watcher.requests.size(), 4U);

  const core::ServerCounters counters = site.server.Counters();
  EXPECT_EQ(counters.requests, 3U);
  EXPECT_EQ(counters.exceptions, 2U);
  EXPECT_EQ(counters.ignored, 1U);

  site.server.SetOnRequest(nullptr);
  EXPECT_EQ(Ask(site.server, client, ReadRequest(11, 1)), OneRegister(11, 1, 0x1111));
  EXPECT_EQ(watcher.requests.size(), 4U) << "nobody is asked any more";
}

TEST(UdpServerLateReplies, ARequestIsAnsweredWhenItsAnswerIsThere) {
  TwoUnits site;
  Watcher watcher;
  watcher.decide = [](const UdpRequest &request) {
    return request.unit_id == 2 ? core::RequestDecision::Later() : core::RequestDecision::Execute();
  };
  site.server.SetOnRequest(&Watcher::Ask, &watcher);
  UdpTransport slow = site.Connect();
  UdpTransport other = site.Connect();

  // Two requests are put off; a poll that put one off says that it served one
  const Bytes first = ReadRequest(21, 2);
  EXPECT_EQ(slow.Write(core::ByteView(first.data(), first.size())), 12);
  int served = 0;
  const auto start = Clock::now();
  while (served == 0 && MsSince(start) < 10000) {
    served = site.server.Poll(100);
  }
  EXPECT_EQ(served, 1);
  Tell(site.server, slow, ReadRequest(22, 2));
  EXPECT_EQ(site.server.Counters().deferred, 2U);
  EXPECT_EQ(site.server.Counters().requests, 0U);

  // Everyone else is served meanwhile
  EXPECT_EQ(Ask(site.server, other, ReadRequest(1, 1)), OneRegister(1, 1, 0x1111));

  // The answers, in the other order: each goes where its request came from, under its transaction id
  ASSERT_EQ(watcher.ids.size(), 3U);
  EXPECT_EQ(site.server.CurrentClient(), nullptr);
  EXPECT_TRUE(site.server.ReplyException(watcher.ids[1], ExceptionCode::kGatewayTargetDeviceFailedToRespond));
  EXPECT_EQ(ReadDatagram(slow, 5000), Exception(22, 2, ExceptionCode::kGatewayTargetDeviceFailedToRespond));
  EXPECT_TRUE(site.server.Reply(watcher.ids[0], Bytes{0x03, 2, 0xAB, 0xCD}));
  EXPECT_EQ(ReadDatagram(slow, 5000), OneRegister(21, 2, 0xABCD));
  EXPECT_TRUE(ReadDatagram(other, 0).empty());
  EXPECT_EQ(site.server.CurrentClient(), nullptr);

  const core::ServerCounters counters = site.server.Counters();
  EXPECT_EQ(counters.replies, 3U);
  EXPECT_EQ(counters.exceptions, 1U);
}

TEST(UdpServerLateReplies, TheFunctionCanAnswerAtOnceItself) {
  TwoUnits site;
  struct Answering {
    UdpServer *server;
    std::vector<uint16_t> told;  // whom the send function was told each reply goes to
  } answering{&site.server, {}};
  site.server.SetOnRequest(
      [](void *context, const UdpRequest &request) {
        auto &self = *static_cast<Answering *>(context);
        EXPECT_TRUE(self.server->Reply(request.Id(), Bytes{0x03, 2, 0x12, 0x34}));
        const UdpClient *client = self.server->CurrentClient();
        EXPECT_NE(client, nullptr);
        EXPECT_EQ(client != nullptr ? client->port : 0, request.client.port) << "still the one being served";
        return core::RequestDecision::Later();
      },
      &answering);
  site.server.SetOnSend([](void *context, const UdpClient &client, core::ByteSpan /*frame*/,
                           size_t & /*size*/) { static_cast<Answering *>(context)->told.push_back(client.port); },
                        &answering);
  UdpTransport client = site.Connect();
  EXPECT_EQ(Ask(site.server, client, ReadRequest(5, 2)), OneRegister(5, 2, 0x1234));
  EXPECT_EQ(site.tank.values[0], 0x2222) << "the unit was not asked";
  EXPECT_EQ(answering.told, (std::vector<uint16_t>{client.Port()}));
}

TEST(UdpServerLateReplies, AReplyNeedsSomewhereToGoAndSomethingToSay) {
  TwoUnits site;
  Watcher watcher;
  watcher.decide = [](const UdpRequest & /*request*/) { return core::RequestDecision::Later(); };
  site.server.SetOnRequest(&Watcher::Ask, &watcher);
  UdpTransport client = site.Connect();
  Tell(site.server, client, ReadRequest(1, 1));
  ASSERT_EQ(watcher.ids.size(), 1U);
  const UdpRequestId to = watcher.ids[0];

  UdpRequestId nowhere = to;
  nowhere.from.size = 0;
  EXPECT_FALSE(site.server.Reply(nowhere, Bytes{0x03, 2, 0, 1}));
  nowhere.from.size = 200;
  EXPECT_FALSE(site.server.Reply(nowhere, Bytes{0x03, 2, 0, 1})) << "not an address this server made";
  EXPECT_FALSE(site.server.Reply(to, Bytes{}));
  EXPECT_FALSE(site.server.Reply(to, Bytes(core::kMaxPduSize + 1, 0x03)));
  EXPECT_TRUE(ReadDatagram(client, 0).empty());
  EXPECT_TRUE(site.server.Reply(to, Bytes{0x03, 2, 0, 1}));
  EXPECT_EQ(ReadDatagram(client, 5000), OneRegister(1, 1, 1));

  site.server.Close();
  EXPECT_FALSE(site.server.Reply(to, Bytes{0x03, 2, 0, 1})) << "a server that is not open sends nothing";
  EXPECT_FALSE(site.server.ReplyException(to, ExceptionCode::kServerDeviceBusy));
}

TEST(UdpServerSendFunction, SeesEveryReplyAndCanChangeOrDropIt) {
  /** @brief Does to every reply what it was last told to do. */
  struct Meddler {
    static void Send(void *meddler, const UdpClient &client, core::ByteSpan frame, size_t &size) {
      Meddler &self = *static_cast<Meddler *>(meddler);
      self.seen.emplace_back(frame.begin(), frame.begin() + static_cast<std::ptrdiff_t>(size));
      self.ports.push_back(client.port);
      self.room = frame.size();
      switch (self.what) {
        case 1:  // another transaction id
          frame[1] ^= 0xFF;
          break;
        case 2:  // nothing at all
          size = 0;
          break;
        case 3:  // cut short
          size = 4;
          break;
        default:
          break;
      }
    }
    /** @brief What it does to the replies from now on. */
    void Do(int next) { what = next; }
    static void Trace(void *meddler, const core::TraceEvent &event) {
      if (event.kind == core::TraceKind::kSent) {
        static_cast<Meddler *>(meddler)->traced.emplace_back(event.bytes.begin(), event.bytes.end());
      }
    }
    int what{0};
    size_t room{0};
    std::vector<Bytes> seen;
    std::vector<uint16_t> ports;
    std::vector<Bytes> traced;
  };
  TwoUnits site;
  Meddler meddler;
  site.server.SetOnSend(&Meddler::Send, &meddler);
  site.server.SetTrace(&Meddler::Trace, &meddler);
  UdpTransport client = site.Connect();

  const Bytes honest = OneRegister(1, 2, 0x2222);
  EXPECT_EQ(Ask(site.server, client, ReadRequest(1, 2)), honest);
  EXPECT_EQ(meddler.room, core::MbapFraming::kMaxAduSize);

  meddler.Do(1);
  Bytes renumbered = honest;
  renumbered[1] ^= 0xFF;
  EXPECT_EQ(Ask(site.server, client, ReadRequest(1, 2)), renumbered);

  meddler.Do(2);
  Tell(site.server, client, ReadRequest(1, 2));

  meddler.Do(3);
  const Bytes cut(honest.begin(), honest.begin() + 4);
  EXPECT_EQ(Ask(site.server, client, ReadRequest(1, 2)), cut);

  // It was shown what the server made, each time, and the trace shows what went out
  EXPECT_EQ(meddler.seen, (std::vector<Bytes>{honest, honest, honest, honest}));
  EXPECT_EQ(meddler.ports, std::vector<uint16_t>(4, client.Port()));
  EXPECT_EQ(meddler.traced, (std::vector<Bytes>{honest, renumbered, cut}));
  EXPECT_EQ(site.server.Counters().replies, 4U) << "the counters count what the server made";

  // Replies that are given later pass through it as well
  meddler.Do(1);
  Watcher watcher;
  watcher.decide = [](const UdpRequest & /*request*/) { return core::RequestDecision::Later(); };
  site.server.SetOnRequest(&Watcher::Ask, &watcher);
  Tell(site.server, client, ReadRequest(1, 2));
  ASSERT_EQ(watcher.ids.size(), 1U);
  EXPECT_TRUE(site.server.Reply(watcher.ids[0], Bytes{0x03, 2, 0x22, 0x22}));
  EXPECT_EQ(ReadDatagram(client, 5000), renumbered);
  meddler.Do(2);
  EXPECT_FALSE(site.server.Reply(watcher.ids[0], Bytes{0x03, 2, 0x22, 0x22})) << "nothing was sent";

  site.server.SetOnRequest(nullptr);
  site.server.SetOnSend(nullptr);
  EXPECT_EQ(Ask(site.server, client, ReadRequest(1, 2)), honest);
}
