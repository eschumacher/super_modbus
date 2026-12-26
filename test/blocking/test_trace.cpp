// Tracing and counters: what a client, a server, a master and a slave tell about the link they are on.
#include <cstdio>
#include <gtest/gtest.h>
#include <string>
#include <utility>
#include <vector>
#include "../support/test_support.hpp"
#include "super_modbus/blocking/trace_printer.hpp"

using namespace supermb;        // NOLINT(google-build-using-namespace)
using namespace supermb::test;  // NOLINT(google-build-using-namespace)
using core::Request;
using core::Status;
using core::TraceKind;

namespace {

constexpr uint8_t kUnit = 17;

/** @brief Keeps what a trace function is told. */
struct Recorder {
  std::vector<std::pair<TraceKind, Bytes>> events;

  static void Trace(void *recorder, const core::TraceEvent &event) {
    static_cast<Recorder *>(recorder)->events.emplace_back(event.kind, Bytes(event.bytes.begin(), event.bytes.end()));
  }

  /** @brief The frames sent, in order. */
  [[nodiscard]] std::vector<Bytes> Sent() const {
    std::vector<Bytes> frames;
    for (const auto &[kind, bytes] : events) {
      if (kind == TraceKind::kSent) {
        frames.push_back(bytes);
      }
    }
    return frames;
  }
  /** @brief Everything received, in one piece. */
  [[nodiscard]] Bytes Received() const {
    Bytes all;
    for (const auto &[kind, bytes] : events) {
      if (kind == TraceKind::kReceived) {
        all.insert(all.end(), bytes.begin(), bytes.end());
      }
    }
    return all;
  }
  [[nodiscard]] bool HasEmptyEvent() const {
    for (const auto &[kind, bytes] : events) {
      if (bytes.empty()) {
        return true;
      }
    }
    return false;
  }
};

/** @brief A frame as a bit error or a foreign protocol leaves it. */
template <typename P>
Bytes Damaged(Bytes frame) {
  if (P::kSerial) {
    frame.at(frame.size() - 3) ^= 0x01;  // caught by the checksum (for ASCII: a different valid digit)
  } else {
    frame.at(2) = 0x01;  // TCP has no checksum; a protocol id that is not Modbus
  }
  return frame;
}

Bytes Join(const Bytes &a, const Bytes &b) {
  Bytes both = a;
  both.insert(both.end(), b.begin(), b.end());
  return both;
}

/** @brief Holding registers that read as their own address and take any value. */
class EchoRegisters final : public core::DataModel {
 public:
  ExceptionCode ReadHoldingRegisters(uint16_t address, core::MutableRegisterView out) override {
    for (uint16_t i = 0; i < out.size(); ++i) {
      out.Set(i, static_cast<uint16_t>(address + i));
    }
    return ExceptionCode::kNone;
  }
  ExceptionCode WriteHoldingRegisters(uint16_t /*address*/, core::RegisterView /*values*/) override {
    return ExceptionCode::kNone;
  }
};

const Bytes kReadOneRegister{0x03, 0x00, 0x00, 0x00, 0x01};
const Bytes kOneRegister{0x03, 0x02, 0x12, 0x34};
const Bytes kReadOneCoil{0x01, 0x00, 0x00, 0x00, 0x01};
const Bytes kWriteOneRegister{0x06, 0x00, 0x01, 0x00, 0x02};

template <typename P>
class Tracing : public ::testing::Test {
 protected:
  using Framing = typename P::Framing;

  /** @brief Start a request. @return The frame to send */
  Bytes Start(const Request &request, uint32_t now_ms = 0) {
    Bytes tx(Framing::kMaxAduSize);
    const core::Started started = client.Start(request, tx, now_ms);
    EXPECT_EQ(started.status, Status::kPending);
    tx.resize(started.size);
    id = started.id;
    return tx;
  }
  /** @brief Hand bytes to the client. @return How the requests that ended have ended */
  std::vector<Status> Feed(const Bytes &bytes, uint32_t now_ms = 0) {
    std::vector<Status> ended;
    core::ByteView in(bytes);
    core::Reply reply;
    while (client.Poll(in, now_ms, reply)) {
      ended.push_back(reply.status);
    }
    return ended;
  }
  /** @brief The response to the request started last. */
  Bytes Response(const Bytes &pdu) const { return P::Frame(kUnit, id, pdu); }

  /** @brief Hand bytes to the server. @return Its replies */
  std::vector<Bytes> Serve(const Bytes &bytes) {
    std::vector<Bytes> replies;
    Bytes out(Framing::kMaxAduSize);
    core::ByteView in(bytes);
    while (const size_t size = session.Process(in, out)) {
      replies.emplace_back(out.begin(), out.begin() + static_cast<std::ptrdiff_t>(size));
    }
    return replies;
  }

  core::Client<Framing> client;
  uint16_t id{0};
  EchoRegisters model;
  core::ServerSession<Framing> session{model, kUnit};
  Recorder recorder;
};

using Protocols = ::testing::Types<Rtu, Ascii, Tcp>;
TYPED_TEST_SUITE(Tracing, Protocols);

}  // namespace

// ---------------------------------------------------------------------------------------------------------------------
// The client

TYPED_TEST(Tracing, EveryRequestOfAClientEndsInOneCounter) {
  const Request read = Request::ReadHoldingRegisters(kUnit, 0, 1);

  this->Start(read);
  EXPECT_EQ(this->Feed(this->Response(kOneRegister)), std::vector<Status>{Status::kOk});
  this->Start(read);
  EXPECT_EQ(this->Feed(this->Response({0x83, 0x02})), std::vector<Status>{Status::kException});
  this->Start(read);
  EXPECT_EQ(this->Feed({}, 5000), std::vector<Status>{Status::kTimeout});
  this->Start(read, 5000);
  EXPECT_EQ(this->Feed(this->Response({0x03, 0x04, 0x00, 0x00, 0x00, 0x00}), 5000),
            std::vector<Status>{Status::kMalformedResponse});
  this->Start(read, 5000);
  this->client.Abort();
  EXPECT_EQ(this->Feed({}, 5000), std::vector<Status>{Status::kTransportError});
  uint32_t broadcasts = 0;
  if (TypeParam::kSerial) {  // nobody answers a broadcast: it is over, and well, once it is sent
    this->Start(Request::WriteSingleRegister(0, 1, 2), 5000);
    EXPECT_EQ(this->Feed({}, 5000), std::vector<Status>{Status::kOk});
    broadcasts = 1;
  }

  core::ClientCounters counters = this->client.Counters();
  EXPECT_EQ(counters.requests, 5U + broadcasts);
  EXPECT_EQ(counters.ok, 1U + broadcasts);
  EXPECT_EQ(counters.exceptions, 1U);
  EXPECT_EQ(counters.timeouts, 1U);
  EXPECT_EQ(counters.malformed, 1U);
  EXPECT_EQ(counters.aborted, 1U);
  EXPECT_EQ(counters.framing_errors, 0U);
  EXPECT_EQ(counters.unexpected_frames, 0U);
  EXPECT_EQ(counters.bad_frames, 0U);

  this->client.ResetCounters();
  counters = this->client.Counters();
  EXPECT_EQ(
      counters.requests + counters.ok + counters.exceptions + counters.timeouts + counters.malformed + counters.aborted,
      0U);
}

TYPED_TEST(Tracing, AClientCountsDamagedFrames) {
  this->Start(Request::ReadHoldingRegisters(kUnit, 0, 1));
  const std::vector<Status> ended = this->Feed(Damaged<TypeParam>(this->Response(kOneRegister)));
  core::ClientCounters counters = this->client.Counters();
  EXPECT_EQ(counters.bad_frames, 1U);
  if (TypeParam::kSerial) {
    // A checksum failed: the frame is dropped, and the request waits on until its time is up
    EXPECT_TRUE(ended.empty());
    EXPECT_EQ(this->Feed({}, 5000), std::vector<Status>{Status::kTimeout});
    counters = this->client.Counters();
    EXPECT_EQ(counters.timeouts, 1U);
    EXPECT_EQ(counters.framing_errors, 0U);
  } else {
    // What follows a bad header cannot be told apart any more: the request ends there
    EXPECT_EQ(ended, std::vector<Status>{Status::kFramingError});
    EXPECT_EQ(counters.framing_errors, 1U);
    EXPECT_EQ(counters.timeouts, 0U);
  }
  EXPECT_EQ(counters.bad_frames, 1U);
  EXPECT_EQ(counters.unexpected_frames, 0U);

  this->client.ResetCounters();
  EXPECT_EQ(this->client.Counters().bad_frames, 0U);
}

TYPED_TEST(Tracing, AClientCountsValidFramesThatAnswerNothing) {
  this->Start(Request::ReadHoldingRegisters(kUnit, 0, 1));
  // On a serial line another device's response; over TCP the response to a request that is no longer waited for
  const Bytes stray = TypeParam::kSerial ? TypeParam::Frame(kUnit + 1, 0, kOneRegister)
                                         : TypeParam::Frame(kUnit, static_cast<uint16_t>(this->id + 100), kOneRegister);
  EXPECT_TRUE(this->Feed(stray).empty());
  EXPECT_EQ(this->client.Counters().unexpected_frames, 1U);
  EXPECT_EQ(this->client.Counters().bad_frames, 0U);

  // The request is still waiting, and its response still counts
  EXPECT_EQ(this->Feed(this->Response(kOneRegister)), std::vector<Status>{Status::kOk});
  EXPECT_EQ(this->client.Counters().ok, 1U);
  EXPECT_EQ(this->client.Counters().unexpected_frames, 1U);
}

TYPED_TEST(Tracing, AClientTracesEveryFrameSentAndEveryByteReceivedOnce) {
  this->client.SetTrace(&Recorder::Trace, &this->recorder);
  const Bytes request = this->Start(Request::ReadHoldingRegisters(kUnit, 0, 1));
  ASSERT_EQ(this->recorder.events.size(), 1U);
  EXPECT_EQ(this->recorder.events[0], std::make_pair(TraceKind::kSent, request));

  // The response arrives in two pieces
  const Bytes response = this->Response(kOneRegister);
  const Bytes head(response.begin(), response.begin() + 3);
  const Bytes tail(response.begin() + 3, response.end());
  EXPECT_TRUE(this->Feed(head).empty());
  EXPECT_EQ(this->Feed(tail), std::vector<Status>{Status::kOk});
  EXPECT_EQ(this->recorder.Received(), response);
  EXPECT_EQ(this->recorder.Sent(), std::vector<Bytes>{request});

  // Nothing received, nothing traced
  const size_t events = this->recorder.events.size();
  EXPECT_TRUE(this->Feed({}).empty());
  EXPECT_EQ(this->recorder.events.size(), events);
  EXPECT_FALSE(this->recorder.HasEmptyEvent());

  // Turned off again
  this->client.SetTrace(nullptr);
  this->Start(Request::ReadHoldingRegisters(kUnit, 0, 1));
  EXPECT_EQ(this->Feed(this->Response(kOneRegister)), std::vector<Status>{Status::kOk});
  EXPECT_EQ(this->recorder.events.size(), events);
}

TEST(TracingTcp, TwoResponsesInOneReadAreTracedOnce) {
  // Poll() is called again with what the first response left over; those bytes must not be traced a second time
  core::Client<core::MbapFraming> client;
  Recorder recorder;
  client.SetTrace(&Recorder::Trace, &recorder);
  Bytes tx(core::MbapFraming::kMaxAduSize);
  const core::Started first = client.Start(Request::ReadHoldingRegisters(kUnit, 0, 1), tx, 0);
  const core::Started second = client.Start(Request::ReadHoldingRegisters(kUnit, 1, 1), tx, 0);
  ASSERT_EQ(second.status, Status::kPending);

  const Bytes both = Join(Tcp::Frame(kUnit, second.id, kOneRegister), Tcp::Frame(kUnit, first.id, kOneRegister));
  core::ByteView in(both);
  core::Reply reply;
  int ended = 0;
  while (client.Poll(in, 0, reply)) {
    EXPECT_EQ(reply.status, Status::kOk);
    ++ended;
  }
  EXPECT_EQ(ended, 2);
  EXPECT_EQ(recorder.Received(), both);
  EXPECT_EQ(recorder.Sent().size(), 2U);
  EXPECT_EQ(client.Counters().ok, 2U);
}

// ---------------------------------------------------------------------------------------------------------------------
// The server

TYPED_TEST(Tracing, AServerCountsWhatBecameOfEveryFrame) {
  // Two requests in one read: one it can answer, one its data model refuses
  const Bytes two = Join(TypeParam::Frame(kUnit, 1, kReadOneRegister), TypeParam::Frame(kUnit, 2, kReadOneCoil));
  EXPECT_EQ(this->Serve(two).size(), 2U);
  core::ServerCounters counters = this->session.Counters();
  EXPECT_EQ(counters.requests, 2U);
  EXPECT_EQ(counters.replies, 2U);
  EXPECT_EQ(counters.exceptions, 1U);
  EXPECT_EQ(counters.broadcasts, 0U);
  EXPECT_EQ(counters.ignored, 0U);
  EXPECT_EQ(counters.bad_frames, 0U);

  // For another unit
  EXPECT_TRUE(this->Serve(TypeParam::Frame(kUnit + 1, 3, kReadOneRegister)).empty());
  EXPECT_EQ(this->session.Counters().ignored, 1U);
  EXPECT_EQ(this->session.Counters().requests, 2U);

  // Unit 0: on a serial line a broadcast, which is carried out if it is a write and never answered; over TCP this
  // device, which answers
  const bool serial = TypeParam::kSerial;
  EXPECT_EQ(this->Serve(TypeParam::Frame(0, 4, kWriteOneRegister)).size(), serial ? 0U : 1U);
  EXPECT_EQ(this->Serve(TypeParam::Frame(0, 5, kReadOneRegister)).size(), serial ? 0U : 1U);
  counters = this->session.Counters();
  EXPECT_EQ(counters.requests, serial ? 3U : 4U);
  EXPECT_EQ(counters.broadcasts, serial ? 1U : 0U);
  EXPECT_EQ(counters.replies, serial ? 2U : 4U);
  EXPECT_EQ(counters.ignored, serial ? 2U : 1U);
  EXPECT_EQ(counters.exceptions, 1U);
  EXPECT_EQ(counters.bad_frames, 0U);

  // A frame that was damaged on the way
  EXPECT_TRUE(this->Serve(Damaged<TypeParam>(TypeParam::Frame(kUnit, 6, kReadOneRegister))).empty());
  EXPECT_EQ(this->session.Counters().bad_frames, 1U);
  EXPECT_EQ(this->session.Counters().requests, counters.requests);

  this->session.ResetCounters();
  counters = this->session.Counters();
  EXPECT_EQ(counters.requests + counters.replies + counters.exceptions + counters.broadcasts + counters.ignored +
                counters.bad_frames,
            0U);
}

TYPED_TEST(Tracing, AServerTracesEveryByteReceivedOnceAndEveryReply) {
  this->session.SetTrace(&Recorder::Trace, &this->recorder);
  const Bytes two = Join(TypeParam::Frame(kUnit, 1, kReadOneRegister), TypeParam::Frame(kUnit, 2, kReadOneCoil));
  const std::vector<Bytes> replies = this->Serve(two);
  ASSERT_EQ(replies.size(), 2U);
  EXPECT_EQ(this->recorder.Received(), two);
  EXPECT_EQ(this->recorder.Sent(), replies);
  EXPECT_FALSE(this->recorder.HasEmptyEvent());
  // In the order it happened: the first reply is traced before the second request is
  ASSERT_GE(this->recorder.events.size(), 4U);
  EXPECT_EQ(this->recorder.events.front().first, TraceKind::kReceived);
  EXPECT_EQ(this->recorder.events.back(), std::make_pair(TraceKind::kSent, replies[1]));
  size_t first_reply = 0;
  while (this->recorder.events[first_reply].first != TraceKind::kSent) {
    ++first_reply;
  }
  Bytes before_first_reply;
  for (size_t i = 0; i < first_reply; ++i) {
    before_first_reply.insert(before_first_reply.end(), this->recorder.events[i].second.begin(),
                              this->recorder.events[i].second.end());
  }
  EXPECT_EQ(before_first_reply, TypeParam::Frame(kUnit, 1, kReadOneRegister));
}

// ---------------------------------------------------------------------------------------------------------------------
// The blocking classes

TYPED_TEST(Tracing, AMasterTracesAndCountsItsRequests) {
  ScriptedTransport transport;
  typename TypeParam::Master master(transport);
  MasterBase &base = master;  // as any master
  base.SetTrace(&Recorder::Trace, &this->recorder);
  master.SetTimeout(5);

  const Bytes response = TypeParam::Frame(kUnit, 1, kOneRegister);
  transport.replies.push_back(response);
  EXPECT_EQ(master.ReadHoldingRegisters(kUnit, 0, 1), std::vector<uint16_t>{0x1234});
  ASSERT_EQ(transport.written.size(), 1U);
  EXPECT_EQ(this->recorder.Sent(), std::vector<Bytes>{transport.written[0]});
  EXPECT_EQ(this->recorder.Received(), response);
  EXPECT_EQ(base.Counters().requests, 1U);
  EXPECT_EQ(base.Counters().ok, 1U);

  // A request that is not answered is sent again as often as asked for, and counted every time
  master.SetRetries(2);
  EXPECT_EQ(master.ReadHoldingRegisters(kUnit, 0, 1).status(), Status::kTimeout);
  EXPECT_EQ(transport.written.size(), 4U);
  EXPECT_EQ(this->recorder.Sent().size(), 4U);
  EXPECT_EQ(base.Counters().requests, 4U);
  EXPECT_EQ(base.Counters().timeouts, 3U);
  EXPECT_EQ(base.Counters().ok, 1U);

  base.ResetCounters();
  EXPECT_EQ(base.Counters().requests, 0U);
  EXPECT_EQ(base.Counters().timeouts, 0U);
}

TYPED_TEST(Tracing, ASlaveTracesAndCountsItsRequests) {
  ScriptedTransport transport;
  typename TypeParam::Slave slave(kUnit);
  slave.AddHoldingRegisters({0, 10});
  slave.SetTrace(&Recorder::Trace, &this->recorder);

  const Bytes request = TypeParam::Frame(kUnit, 7, kReadOneRegister);
  transport.Receive(request);
  EXPECT_TRUE(slave.ProcessIncomingFrame(transport, 2000));
  ASSERT_EQ(transport.written.size(), 1U);
  EXPECT_EQ(this->recorder.Received(), request);
  EXPECT_EQ(this->recorder.Sent(), std::vector<Bytes>{transport.written[0]});

  // Something it refuses, something for another unit, something damaged
  transport.Receive(TypeParam::Frame(kUnit, 8, kReadOneCoil));
  EXPECT_TRUE(slave.Poll(transport));
  transport.Receive(TypeParam::Frame(kUnit + 1, 9, kReadOneRegister));
  EXPECT_FALSE(slave.Poll(transport));
  transport.Receive(Damaged<TypeParam>(request));
  EXPECT_FALSE(slave.ProcessIncomingFrame(transport, 10));

  const core::ServerCounters counters = slave.Counters();
  EXPECT_EQ(counters.requests, 2U);
  EXPECT_EQ(counters.replies, 2U);
  EXPECT_EQ(counters.exceptions, 1U);
  EXPECT_EQ(counters.ignored, 1U);
  EXPECT_EQ(counters.bad_frames, 1U);
  EXPECT_EQ(counters.broadcasts, 0U);

  slave.ResetCounters();
  EXPECT_EQ(slave.Counters().requests, 0U);
  EXPECT_EQ(slave.Counters().bad_frames, 0U);
}

// ---------------------------------------------------------------------------------------------------------------------
// The decoders' own count

TEST(TracingRtu, DroppedBytesCountOncePerDamagedFrame) {
  core::RtuFraming::Decoder decoder(core::Direction::kResponse);
  const Bytes good = Rtu::Frame(kUnit, 0, kOneRegister);
  const auto feed = [&decoder](const Bytes &bytes) {
    core::ByteView in(bytes);
    int frames = 0;
    while (decoder.Next(in)) {
      ++frames;
    }
    return frames;
  };

  EXPECT_EQ(feed(good), 1);
  EXPECT_EQ(decoder.Errors(), 0U);

  // A damaged frame takes several bytes to get past, and is one error. What is left of it can look like the start
  // of a longer frame, so the frame behind it is found for certain only once the line goes quiet.
  for (uint32_t errors = 1; errors <= 2; ++errors) {
    const int found = feed(Join(Damaged<Rtu>(good), good));
    EXPECT_EQ(found + (decoder.NotifyIdle() ? 1 : 0), 1);
    EXPECT_EQ(decoder.Frame().pdu.size(), kOneRegister.size());
    EXPECT_EQ(decoder.Errors(), errors);
  }

  // A frame cut short is found out when the line goes quiet
  EXPECT_EQ(feed(Bytes(good.begin(), good.begin() + 4)), 0);
  EXPECT_EQ(decoder.Errors(), 2U);
  EXPECT_FALSE(decoder.NotifyIdle());
  EXPECT_EQ(decoder.Errors(), 3U);
  EXPECT_FALSE(decoder.NotifyIdle());  // nothing left: a quiet line is no error
  EXPECT_EQ(decoder.Errors(), 3U);

  decoder.Reset();
  EXPECT_EQ(decoder.Errors(), 3U);  // kept: Reset() forgets bytes, not history
  decoder.ResetErrors();
  EXPECT_EQ(decoder.Errors(), 0U);
}

TEST(TracingAscii, EveryFrameBegunAndNotFinishedCounts) {
  core::AsciiFraming::Decoder decoder(core::Direction::kResponse);
  const auto feed = [&decoder](const std::string &text) {
    const Bytes bytes(text.begin(), text.end());
    core::ByteView in(bytes);
    int frames = 0;
    while (decoder.Next(in)) {
      ++frames;
    }
    return frames;
  };
  const Bytes frame = Ascii::Frame(kUnit, 0, kOneRegister);
  const std::string good(frame.begin(), frame.end());

  EXPECT_EQ(feed(good), 1);
  EXPECT_EQ(feed("noise between frames is not a frame" + good), 1);
  EXPECT_EQ(decoder.Errors(), 0U);

  const Bytes damaged = Damaged<Ascii>(frame);
  EXPECT_EQ(feed(std::string(damaged.begin(), damaged.end())), 0);  // the LRC does not fit
  EXPECT_EQ(decoder.Errors(), 1U);
  EXPECT_EQ(feed(":11G3\r\n"), 0);  // not a hex digit
  EXPECT_EQ(decoder.Errors(), 2U);
  EXPECT_EQ(feed(":1103" + good), 1);  // a frame begins before the one in front of it has ended
  EXPECT_EQ(decoder.Errors(), 3U);
  EXPECT_EQ(feed(":1103"), 0);  // cut short, as the quiet line shows
  EXPECT_FALSE(decoder.NotifyIdle());
  EXPECT_EQ(decoder.Errors(), 4U);
  EXPECT_FALSE(decoder.NotifyIdle());
  EXPECT_EQ(decoder.Errors(), 4U);

  decoder.ResetErrors();
  EXPECT_EQ(decoder.Errors(), 0U);
}

// ---------------------------------------------------------------------------------------------------------------------
// The printer

namespace {

/** @brief What a printer wrote, line by line, without the time each line begins with. */
std::vector<std::string> Printed(TracePrinter::Format format,
                                 const std::vector<std::pair<TraceKind, std::string>> &events) {
  const std::string path = ::testing::TempDir() + "super_modbus_trace_" +
                           ::testing::UnitTest::GetInstance()->current_test_info()->name() + ".txt";
  std::FILE *file = std::fopen(path.c_str(), "w+");
  EXPECT_NE(file, nullptr);
  if (file == nullptr) {
    return {};
  }
  {
    TracePrinter printer(file, format);
    for (const auto &[kind, text] : events) {
      const Bytes bytes(text.begin(), text.end());
      TracePrinter::Trace(&printer, core::TraceEvent{kind, core::ByteView(bytes)});
    }
  }  // the printer ends its last line
  std::rewind(file);
  std::vector<std::string> lines;
  std::string line;
  for (int c = std::fgetc(file); c != EOF; c = std::fgetc(file)) {
    if (c == '\n') {
      EXPECT_GE(line.size(), 12U) << line;
      EXPECT_EQ(line.substr(0, 7).find_first_not_of(" 0123456789"), std::string::npos) << line;
      EXPECT_EQ(line[7], '.');
      lines.push_back(line.size() >= 12 ? line.substr(12) : line);
      line.clear();
    } else {
      line.push_back(static_cast<char>(c));
    }
  }
  EXPECT_TRUE(line.empty()) << "the last line has no end: " << line;
  (void)std::fclose(file);
  (void)std::remove(path.c_str());
  return lines;
}

}  // namespace

TEST(TracePrinterTest, PrintsOneLinePerFrame) {
  const std::vector<std::string> lines =
      Printed(TracePrinter::Format::kHex, {{TraceKind::kSent, std::string("\x01\x03\x00\xFF", 4)},
                                           {TraceKind::kReceived, "\x01\x03"},
                                           {TraceKind::kReceived, "\x02\x12\x34"},
                                           {TraceKind::kSent, "\x11"},
                                           {TraceKind::kSent, "\x12"},
                                           {TraceKind::kReceived, "\x7F"}});
  EXPECT_EQ(lines, (std::vector<std::string>{"TX 01 03 00 FF", "RX 01 03 02 12 34", "TX 11", "TX 12", "RX 7F"}));
}

TEST(TracePrinterTest, PrintsModbusAsciiAsText) {
  const std::vector<std::string> lines =
      Printed(TracePrinter::Format::kText, {{TraceKind::kSent, ":110300000001EB\r\n"},
                                            {TraceKind::kReceived, ":1103"},
                                            {TraceKind::kReceived, std::string("02\x01\\", 4)},
                                            {TraceKind::kReceived, "\r\n"}});
  EXPECT_EQ(lines, (std::vector<std::string>{"TX :110300000001EB\\r\\n", "RX :110302\\x01\\x5C\\r\\n"}));
}
