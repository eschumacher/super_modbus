#include <array>
#include <cstdint>
#include <gtest/gtest.h>
#include <map>
#include <string>
#include <vector>
#include "array_model.hpp"
#include "super_modbus/core/core.hpp"

using namespace supermb;        // NOLINT(google-build-using-namespace)
using namespace supermb::core;  // NOLINT(google-build-using-namespace)

namespace {

using supermb::test::ArrayModel;
using Bytes = std::vector<uint8_t>;

template <typename Framing>
Bytes Frame(uint8_t unit_id, uint16_t transaction_id, const Bytes &pdu) {
  Bytes out(Framing::kMaxAduSize);
  out.resize(Framing::Encode(Adu(unit_id, transaction_id, pdu), out));
  return out;
}

/** @brief Records the replies a client hands to its function. */
struct Recorder {
  struct Entry {
    uint16_t id;
    Status status;
    Bytes pdu;
  };
  std::vector<Entry> entries;

  static void OnReply(void *context, const Reply &reply) {
    static_cast<Recorder *>(context)->entries.push_back(
        {reply.id, reply.status, Bytes(reply.pdu.begin(), reply.pdu.end())});
  }
};

template <typename Framing>
class EventClient : public ::testing::Test {
 public:
  static constexpr uint8_t kUnit = 1;

  Started Start(const Request &request, uint32_t now_ms = 0) { return client.Start(request, tx, now_ms); }

  /** @brief What the server answers to the frame in `tx`. */
  Bytes Serve(size_t size) {
    Bytes reply(Framing::kMaxAduSize);
    ByteView in(tx, size);
    reply.resize(server.Process(in, reply));
    return reply;
  }

  bool Poll(const Bytes &bytes, uint32_t now_ms, Reply &reply) {
    ByteView in(bytes);
    return client.Poll(in, now_ms, reply);
  }

  /** @brief Send `request` to the server and return how it ended. */
  Reply Exchange(const Request &request) {
    const Started started = Start(request);
    EXPECT_EQ(started.status, Status::kPending);
    EXPECT_GT(started.size, 0U);
    Reply reply;
    response = Serve(started.size);
    EXPECT_TRUE(Poll(response, 0, reply));
    EXPECT_EQ(reply.id, started.id);
    EXPECT_EQ(client.Outstanding(), 0U);
    return reply;
  }

  /** @brief Start a read of one holding register and answer it with `pdu`. */
  Reply Answer(const Bytes &pdu, const Request &request = Request::ReadHoldingRegisters(kUnit, 0, 1)) {
    const Started started = Start(request);
    EXPECT_EQ(started.status, Status::kPending);
    Reply reply;
    response = Frame<Framing>(kUnit, started.id, pdu);
    EXPECT_TRUE(Poll(response, 0, reply));
    return reply;
  }

  ArrayModel model;
  ServerSession<Framing> server{model, kUnit};
  Client<Framing, 4> client;
  uint8_t tx[Framing::kMaxAduSize]{};
  Bytes response;  // keeps the bytes alive that a Reply was decoded from
};

using Framings = ::testing::Types<RtuFraming, AsciiFraming, MbapFraming>;
TYPED_TEST_SUITE(EventClient, Framings);

using RtuEventClient = EventClient<RtuFraming>;
using TcpEventClient = EventClient<MbapFraming>;

}  // namespace

TYPED_TEST(EventClient, ReadsAndWritesRegisters) {
  const std::array<uint16_t, 3> values{0x1234, 0xABCD, 7};
  EXPECT_EQ(this->Exchange(Request::WriteMultipleRegisters(1, 10, values)).status, Status::kOk);
  EXPECT_EQ(this->Exchange(Request::WriteSingleRegister(1, 13, 99)).status, Status::kOk);

  const Reply reply = this->Exchange(Request::ReadHoldingRegisters(1, 10, 4));
  ASSERT_EQ(reply.status, Status::kOk);
  const RegisterView registers = reply.Registers();
  ASSERT_EQ(registers.size(), 4U);
  EXPECT_EQ(registers[0], 0x1234);
  EXPECT_EQ(registers[1], 0xABCD);
  EXPECT_EQ(registers[2], 7);
  EXPECT_EQ(registers[3], 99);
  EXPECT_EQ(reply.Bits().size(), 0U);
  EXPECT_EQ(reply.Data().size(), 8U);

  this->model.input[5] = 4242;
  const Reply input = this->Exchange(Request::ReadInputRegisters(1, 5, 1));
  ASSERT_EQ(input.Registers().size(), 1U);
  EXPECT_EQ(input.Registers()[0], 4242);
}

TYPED_TEST(EventClient, ReadsAndWritesBits) {
  const std::array<bool, 10> values{true, false, true, true, false, false, true, false, true, true};
  EXPECT_EQ(this->Exchange(Request::WriteMultipleCoils(1, 20, values)).status, Status::kOk);
  EXPECT_EQ(this->Exchange(Request::WriteSingleCoil(1, 30, true)).status, Status::kOk);
  EXPECT_EQ(this->Exchange(Request::WriteSingleCoil(1, 20, false)).status, Status::kOk);

  const Reply reply = this->Exchange(Request::ReadCoils(1, 20, 11));
  ASSERT_EQ(reply.status, Status::kOk);
  const BitView bits = reply.Bits();
  ASSERT_EQ(bits.size(), 11U);
  EXPECT_FALSE(bits[0]);
  for (size_t i = 1; i < values.size(); ++i) {
    EXPECT_EQ(bits[i], values[i]) << i;
  }
  EXPECT_TRUE(bits[10]);
  EXPECT_EQ(reply.Registers().size(), 0U);

  EXPECT_EQ(this->Exchange(Request::ReadDiscreteInputs(1, 30, 1)).Bits().size(), 1U);
}

TYPED_TEST(EventClient, MaskWriteAndReadWrite) {
  this->model.holding[4] = 0x0012;
  EXPECT_EQ(this->Exchange(Request::MaskWriteRegister(1, 4, 0x00F2, 0x0025)).status, Status::kOk);
  EXPECT_EQ(this->model.holding[4], 0x0017);  // the example of the specification

  const std::array<uint16_t, 2> values{11, 22};
  const Reply reply = this->Exchange(Request::ReadWriteRegisters(1, 4, 3, 5, values));
  ASSERT_EQ(reply.status, Status::kOk);
  ASSERT_EQ(reply.Registers().size(), 3U);
  EXPECT_EQ(reply.Registers()[0], 0x0017);
  EXPECT_EQ(reply.Registers()[1], 11);  // written before reading
  EXPECT_EQ(reply.Registers()[2], 22);
}

TYPED_TEST(EventClient, FifoAndFileRecords) {
  this->model.fifo = {5, 6, 7};
  const Reply fifo = this->Exchange(Request::ReadFifoQueue(1, 0));
  ASSERT_EQ(fifo.status, Status::kOk);
  ASSERT_EQ(fifo.Registers().size(), 3U);
  EXPECT_EQ(fifo.Registers()[2], 7);

  this->model.file.resize(20);
  const std::array<uint16_t, 3> values{100, 200, 300};
  EXPECT_EQ(this->Exchange(Request::WriteFileRecord(1, 4, 7, values)).status, Status::kOk);

  const std::array<FileRecordRef, 2> records{{{4, 7, 2}, {4, 9, 1}}};
  const Reply reply = this->Exchange(Request::ReadFileRecords(1, records));
  ASSERT_EQ(reply.status, Status::kOk);
  ByteView data = reply.Data();
  RegisterView first;
  RegisterView second;
  ASSERT_EQ(NextFileRecord(data, 2, ByteOrder::BigEndian, first), Status::kOk);
  ASSERT_EQ(NextFileRecord(data, 1, ByteOrder::BigEndian, second), Status::kOk);
  EXPECT_TRUE(data.empty());
  EXPECT_EQ(first[0], 100);
  EXPECT_EQ(first[1], 200);
  EXPECT_EQ(second[0], 300);
}

TYPED_TEST(EventClient, DeviceInformation) {
  const Reply status = this->Exchange(Request::ReadExceptionStatus(1));
  ASSERT_EQ(status.status, Status::kOk);
  EXPECT_EQ(status.ExceptionStatus(), 0x6D);
  EXPECT_EQ(status.Registers().size(), 0U);

  const Reply id = this->Exchange(Request::ReportServerId(1));
  ASSERT_EQ(id.status, Status::kOk);
  ASSERT_EQ(id.Data().size(), 2U);
  EXPECT_EQ(id.Data()[0], 0x2A);

  const std::array<uint8_t, 2> echo{0xA5, 0x37};
  const Reply loopback = this->Exchange(Request::Diagnostics(1, 0, echo));
  ASSERT_EQ(loopback.status, Status::kOk);
  ASSERT_EQ(loopback.Data().size(), 2U);
  EXPECT_EQ(loopback.Data()[1], 0x37);

  uint16_t status_word = 1;
  uint16_t event_count = 0;
  const Reply counter = this->Exchange(Request::GetCommEventCounter(1));
  ASSERT_TRUE(counter.EventCounter(status_word, event_count));
  EXPECT_EQ(status_word, 0);
  EXPECT_GT(event_count, 0);
  EXPECT_FALSE(loopback.EventCounter(status_word, event_count));

  const Reply log = this->Exchange(Request::GetCommEventLog(1));
  ASSERT_EQ(log.status, Status::kOk);
  EXPECT_GE(log.Data().size(), 6U);
}

TYPED_TEST(EventClient, ReadsTheDeviceIdentification) {
  this->model.identity = {{0, "Acme"}, {1, "X1"}, {2, "1.0"}, {4, "Pump"}, {0x80, "own"}};

  Reply reply = this->Exchange(Request::ReadDeviceIdentification(1));
  ASSERT_EQ(reply.status, Status::kOk);
  DeviceId id = reply.DeviceId();
  EXPECT_EQ(id.code, DeviceIdCode::kBasic);
  EXPECT_EQ(id.conformity, 0x83);
  EXPECT_FALSE(id.more_follows);
  EXPECT_EQ(id.object_count, 3);
  std::map<uint8_t, std::string> objects;
  uint8_t object_id = 0;
  ByteView value;
  while (id.Next(object_id, value)) {
    objects[object_id] = std::string(value.begin(), value.end());
  }
  EXPECT_EQ(objects, (std::map<uint8_t, std::string>{{0, "Acme"}, {1, "X1"}, {2, "1.0"}}));
  EXPECT_FALSE(id.Next(object_id, value));
  // Other accessors have nothing to say about it
  EXPECT_EQ(reply.Registers().size(), 0U);
  EXPECT_EQ(reply.Bits().size(), 0U);

  reply = this->Exchange(Request::ReadDeviceIdentification(1, DeviceIdCode::kExtended, 4));
  ASSERT_EQ(reply.status, Status::kOk);
  id = reply.DeviceId();
  EXPECT_EQ(id.code, DeviceIdCode::kExtended);
  EXPECT_EQ(id.object_count, 2);
  ASSERT_TRUE(id.Next(object_id, value));
  EXPECT_EQ(object_id, 4);
  ASSERT_TRUE(id.Next(object_id, value));
  EXPECT_EQ(object_id, 0x80);
  EXPECT_EQ(std::string(value.begin(), value.end()), "own");

  reply = this->Exchange(Request::ReadDeviceIdentification(1, DeviceIdCode::kIndividual, device_id::kProductCode));
  ASSERT_EQ(reply.status, Status::kOk);
  id = reply.DeviceId();
  ASSERT_TRUE(id.Next(object_id, value));
  EXPECT_EQ(object_id, 1);
  EXPECT_EQ(std::string(value.begin(), value.end()), "X1");
  EXPECT_FALSE(id.Next(object_id, value));

  reply = this->Exchange(Request::ReadDeviceIdentification(1, DeviceIdCode::kIndividual, 3));
  EXPECT_EQ(reply.status, Status::kException);
  EXPECT_EQ(reply.exception, ExceptionCode::kIllegalDataAddress);
  EXPECT_EQ(reply.DeviceId().object_count, 0);
  EXPECT_FALSE(reply.DeviceId().Next(object_id, value));

  // Not a code: refused before anything is sent
  EXPECT_EQ(this->Start(Request::ReadDeviceIdentification(1, static_cast<DeviceIdCode>(0))).status,
            Status::kInvalidArgument);
  EXPECT_EQ(this->Start(Request::ReadDeviceIdentification(1, static_cast<DeviceIdCode>(5))).status,
            Status::kInvalidArgument);
}

TYPED_TEST(EventClient, FollowsADeviceIdentificationOverSeveralResponses) {
  this->model.identity = {{0, std::string(200, 'v')}, {1, std::string(200, 'p')}, {2, std::string(244, 'r')}};
  std::map<uint8_t, std::string> objects;
  uint8_t start = 0;
  int requests = 0;
  for (bool more = true; more; ++requests) {
    ASSERT_LT(requests, 5);
    const Reply reply = this->Exchange(Request::ReadDeviceIdentification(1, DeviceIdCode::kBasic, start));
    ASSERT_EQ(reply.status, Status::kOk);
    DeviceId id = reply.DeviceId();
    uint8_t object_id = 0;
    ByteView value;
    while (id.Next(object_id, value)) {
      objects[object_id] = std::string(value.begin(), value.end());
    }
    more = id.more_follows;
    start = id.next_object_id;
  }
  EXPECT_EQ(requests, 3);
  EXPECT_EQ(objects, this->model.identity);
}

TYPED_TEST(EventClient, ChecksADeviceIdentification) {
  const Request basic = Request::ReadDeviceIdentification(1);
  const Bytes good{0x2B, 0x0E, 0x01, 0x81, 0x00, 0x00, 0x02, 0x00, 0x02, 'A', 'b', 0x01, 0x00};
  EXPECT_EQ(this->Answer(good, basic).status, Status::kOk);
  EXPECT_EQ(this->Answer(good, basic).DeviceId().object_count, 2);
  // The response has to repeat the code that was asked for
  EXPECT_EQ(this->Answer(good, Request::ReadDeviceIdentification(1, DeviceIdCode::kRegular)).status,
            Status::kMalformedResponse);
  // "More follows" is 0x00 or 0xFF
  Bytes bad = good;
  bad[4] = 0x01;
  EXPECT_EQ(this->Answer(bad, basic).status, Status::kMalformedResponse);
  // A code there is none of
  bad = good;
  bad[2] = 0x05;
  EXPECT_EQ(this->Answer(bad, basic).status, Status::kMalformedResponse);
  // A request made from bytes says nothing about the code; the list is still checked
  const Bytes pdu{0x2B, 0x0E, 0x01, 0x00};
  EXPECT_EQ(this->Answer(good, Request::Pdu(1, pdu, ReplyKind::kDeviceId)).status, Status::kOk);
  // An exception is an answer
  const Reply refused = this->Answer({0xAB, 0x01}, basic);
  EXPECT_EQ(refused.status, Status::kException);
  EXPECT_EQ(refused.exception, ExceptionCode::kIllegalFunction);
}

TEST_F(TcpEventClient, ADeviceIdentificationWhoseObjectsDoNotAddUpIsMalformed) {
  // Over TCP the frame says where a response ends, so one whose list disagrees with that can arrive
  const Request basic = Request::ReadDeviceIdentification(1);
  const std::vector<Bytes> malformed{
      {0x2B},
      {0x2B, 0x0E, 0x01, 0x81, 0x00, 0x00},                              // no number of objects
      {0x2B, 0x0E, 0x01, 0x81, 0x00, 0x00, 0x01},                        // an object is missing
      {0x2B, 0x0E, 0x01, 0x81, 0x00, 0x00, 0x01, 0x00},                  // half an object header
      {0x2B, 0x0E, 0x01, 0x81, 0x00, 0x00, 0x01, 0x00, 0x03, 'a', 'b'},  // an object cut short
      {0x2B, 0x0E, 0x01, 0x81, 0x00, 0x00, 0x01, 0x00, 0x01, 'a', 'b'},  // a byte too many
      {0x2B, 0x0E, 0x01, 0x81, 0x00, 0x00, 0x00, 0x00, 0x01, 'a'},       // objects that are not counted
      {0x2B, 0x0D, 0x01, 0x81, 0x00, 0x00, 0x01, 0x00, 0x01, 'a'},       // another encapsulated protocol
  };
  for (const Bytes &pdu : malformed) {
    const Reply reply = Answer(pdu, basic);
    EXPECT_EQ(reply.status, Status::kMalformedResponse) << ::testing::PrintToString(pdu);
    EXPECT_EQ(reply.DeviceId().object_count, 0);
  }
}

TEST_F(RtuEventClient, ADeviceIdentificationEndsWithItsLastObject) {
  // RTU frames have no length field: the client has to follow the objects to know where the response ends, and
  // reports it with the byte that completes it, without waiting for the line to fall silent
  model.identity = {{0, "Acme"}, {1, ""}, {2, "1.0"}, {5, std::string(150, 'm')}};
  const Started started = Start(Request::ReadDeviceIdentification(1, DeviceIdCode::kRegular));
  const Bytes frame = Serve(started.size);
  ASSERT_GT(frame.size(), 150U);
  Reply reply;
  for (size_t i = 0; i + 1 < frame.size(); ++i) {
    ASSERT_FALSE(Poll({frame[i]}, 1, reply)) << i;
    ASSERT_LE(client.BytesWanted(), frame.size() - i - 1) << i;  // never reaches past the frame
  }
  ASSERT_TRUE(Poll({frame.back()}, 1, reply));
  ASSERT_EQ(reply.status, Status::kOk);
  EXPECT_EQ(reply.DeviceId().object_count, 4);
}

TYPED_TEST(EventClient, CustomFunctionCode) {
  const Bytes pdu{0x41, 1, 2, 3};
  const Reply reply = this->Exchange(Request::Pdu(1, pdu));
  ASSERT_EQ(reply.status, Status::kOk);
  EXPECT_EQ(Bytes(reply.pdu.begin(), reply.pdu.end()), (Bytes{0x41, 3, 2, 1}));
  EXPECT_EQ(Bytes(reply.Data().begin(), reply.Data().end()), (Bytes{3, 2, 1}));
  EXPECT_EQ(reply.function_code, 0x41);
}

TYPED_TEST(EventClient, ReportsExceptions) {
  const Reply reply = this->Exchange(Request::ReadHoldingRegisters(1, 500, 1));
  EXPECT_EQ(reply.status, Status::kException);
  EXPECT_EQ(reply.exception, ExceptionCode::kIllegalDataAddress);
  EXPECT_EQ(reply.pdu.size(), 2U);
  EXPECT_EQ(reply.Registers().size(), 0U);
  EXPECT_TRUE(reply.Data().empty());
  EXPECT_EQ(reply.unit_id, 1);
  EXPECT_EQ(reply.function_code, 3);

  // 5 (acknowledge) is an exception like any other: the device has not completed the request
  for (uint8_t code : {1, 2, 3, 4, 5, 6, 8, 10, 11}) {
    const Reply refused = this->Answer({0x83, code});
    EXPECT_EQ(refused.status, Status::kException);
    EXPECT_EQ(static_cast<uint8_t>(refused.exception), code);
  }

  // An exception response that stops after the function code is not one. RTU cannot even deliver it: without a
  // length field, the frame is taken to be longer and never completes.
  if (!std::is_same<TypeParam, RtuFraming>::value) {
    const Reply incomplete = this->Answer({0x83});
    EXPECT_EQ(incomplete.status, Status::kMalformedResponse);
    EXPECT_EQ(incomplete.exception, ExceptionCode::kNone);
  }
}

TYPED_TEST(EventClient, CompletesWithTheLastByte) {
  const Started started = this->Start(Request::ReadHoldingRegisters(1, 0, 2));
  const Bytes frame = this->Serve(started.size);
  Reply reply;
  for (size_t i = 0; i + 1 < frame.size(); ++i) {
    ASSERT_FALSE(this->Poll({frame[i]}, 1, reply)) << i;
  }
  ASSERT_TRUE(this->Poll({frame.back()}, 1, reply));
  EXPECT_EQ(reply.status, Status::kOk);
  EXPECT_FALSE(this->Poll({}, 1, reply));
}

TYPED_TEST(EventClient, RefusesWhatCannotBeSent) {
  const std::array<uint16_t, 124> too_many{};
  const std::array<FileRecordRef, 1> no_length{{{1, 0, 200}}};
  for (const Request &request : {Request::ReadHoldingRegisters(1, 0, 0), Request::ReadHoldingRegisters(1, 0, 126),
                                 Request::ReadCoils(1, 0xFFFF, 2), Request::WriteMultipleRegisters(1, 0, too_many),
                                 Request::WriteMultipleCoils(1, 0, Span<const bool>()),
                                 Request::ReadFileRecords(1, no_length), Request::Pdu(1, ByteView())}) {
    const Started started = this->Start(request);
    EXPECT_EQ(started.size, 0U);
    EXPECT_EQ(started.status, Status::kInvalidArgument);
  }
  // A buffer that cannot hold the frame
  uint8_t small[4];
  EXPECT_EQ(this->client.Start(Request::ReadHoldingRegisters(1, 0, 1), small, 0).size, 0U);
  EXPECT_EQ(this->client.Start(Request::ReadHoldingRegisters(1, 0, 1), ByteSpan(), 0).size, 0U);
  // None of this occupies the client
  EXPECT_EQ(this->client.Outstanding(), 0U);
  uint32_t wait_ms = 0;
  EXPECT_FALSE(this->client.NextTimeout(0, wait_ms));
  EXPECT_EQ(this->Exchange(Request::ReadHoldingRegisters(1, 0, 1)).status, Status::kOk);
}

TYPED_TEST(EventClient, TimesOut) {
  this->client.SetTimeout(250);
  EXPECT_EQ(this->client.GetTimeout(), 250U);
  const Started started = this->Start(Request::ReadHoldingRegisters(1, 0, 1), 1000);
  ASSERT_EQ(started.status, Status::kPending);

  uint32_t wait_ms = 0;
  ASSERT_TRUE(this->client.NextTimeout(1000, wait_ms));
  EXPECT_EQ(wait_ms, 250U);
  ASSERT_TRUE(this->client.NextTimeout(1100, wait_ms));
  EXPECT_EQ(wait_ms, 150U);

  Reply reply;
  EXPECT_FALSE(this->Poll({}, 1249, reply));
  ASSERT_TRUE(this->client.NextTimeout(1300, wait_ms));
  EXPECT_EQ(wait_ms, 0U);
  ASSERT_TRUE(this->Poll({}, 1250, reply));
  EXPECT_EQ(reply.status, Status::kTimeout);
  EXPECT_EQ(reply.id, started.id);
  EXPECT_TRUE(reply.pdu.empty());
  EXPECT_FALSE(this->Poll({}, 5000, reply));
  EXPECT_FALSE(this->client.NextTimeout(5000, wait_ms));
}

TYPED_TEST(EventClient, AResponseThatArrivesWithTheDeadlineCounts) {
  this->client.SetTimeout(100);
  const Started started = this->Start(Request::ReadHoldingRegisters(1, 0, 1), 0);
  Reply reply;
  ASSERT_TRUE(this->Poll(this->Serve(started.size), 5000, reply));
  EXPECT_EQ(reply.status, Status::kOk);
}

TYPED_TEST(EventClient, TimeMayWrap) {
  this->client.SetTimeout(100);
  this->Start(Request::ReadHoldingRegisters(1, 0, 1), 0xFFFFFFF0U);
  Reply reply;
  uint32_t wait_ms = 0;
  EXPECT_FALSE(this->Poll({}, 0x00000010U, reply));  // 32 ms later
  ASSERT_TRUE(this->client.NextTimeout(0x00000010U, wait_ms));
  EXPECT_EQ(wait_ms, 68U);
  ASSERT_TRUE(this->Poll({}, 0x00000054U, reply));  // 100 ms later
  EXPECT_EQ(reply.status, Status::kTimeout);
}

TYPED_TEST(EventClient, ZeroTimeoutWaitsForever) {
  this->client.SetTimeout(0);
  const Started started = this->Start(Request::ReadHoldingRegisters(1, 0, 1), 0);
  Reply reply;
  uint32_t wait_ms = 0;
  EXPECT_FALSE(this->Poll({}, 0xFFFFFFFFU, reply));
  EXPECT_FALSE(this->client.NextTimeout(0xFFFFFFFFU, wait_ms));
  EXPECT_EQ(this->client.Outstanding(), 1U);
  ASSERT_TRUE(this->Poll(this->Serve(started.size), 0, reply));
  EXPECT_EQ(reply.status, Status::kOk);
}

TYPED_TEST(EventClient, ChecksTheResponseAgainstTheRequest) {
  // Two registers where one was asked for
  EXPECT_EQ(this->Answer({0x03, 0x04, 0, 1, 0, 2}).status, Status::kMalformedResponse);
  // A byte count that disagrees with the length
  EXPECT_EQ(this->Answer({0x03, 0x02, 0, 1}).status, Status::kOk);
  const Reply bits = this->Answer({0x01, 0x02, 0xFF, 0xFF}, Request::ReadCoils(1, 0, 8));
  EXPECT_EQ(bits.status, Status::kMalformedResponse);
  EXPECT_EQ(bits.Bits().size(), 0U);
  EXPECT_EQ(bits.pdu.size(), 4U);  // still there to look at

  // Writes have to be repeated back
  const Request write = Request::WriteSingleRegister(1, 5, 0x1234);
  EXPECT_EQ(this->Answer({0x06, 0, 5, 0x12, 0x34}, write).status, Status::kOk);
  EXPECT_EQ(this->Answer({0x06, 0, 5, 0x12, 0x35}, write).status, Status::kMalformedResponse);
  EXPECT_EQ(this->Answer({0x06, 0, 6, 0x12, 0x34}, write).status, Status::kMalformedResponse);
  const std::array<uint16_t, 2> values{1, 2};
  const Request write_many = Request::WriteMultipleRegisters(1, 5, values);
  EXPECT_EQ(this->Answer({0x10, 0, 5, 0, 2}, write_many).status, Status::kOk);
  EXPECT_EQ(this->Answer({0x10, 0, 5, 0, 1}, write_many).status, Status::kMalformedResponse);
  const Request mask = Request::MaskWriteRegister(1, 4, 0x00F2, 0x0025);
  EXPECT_EQ(this->Answer({0x16, 0, 4, 0, 0xF2, 0, 0x25}, mask).status, Status::kOk);
  EXPECT_EQ(this->Answer({0x16, 0, 4, 0, 0xF2, 0, 0x26}, mask).status, Status::kMalformedResponse);

  // Diagnostics repeat the sub-function
  const Request diagnostics = Request::Diagnostics(1, 0x000A);
  EXPECT_EQ(this->Answer({0x08, 0, 0x0A, 0, 0}, diagnostics).status, Status::kOk);
  EXPECT_EQ(this->Answer({0x08, 0, 0x0B, 0, 0}, diagnostics).status, Status::kMalformedResponse);

  EXPECT_EQ(this->Answer({0x07, 0x55}, Request::ReadExceptionStatus(1)).ExceptionStatus(), 0x55);
  EXPECT_EQ(this->Answer({0x0B, 0, 0, 0, 1}, Request::GetCommEventCounter(1)).status, Status::kOk);
  EXPECT_EQ(this->Answer({0x18, 0, 4, 0, 1, 0, 9}, Request::ReadFifoQueue(1, 0)).Registers()[0], 9);
  EXPECT_EQ(this->Answer({0x18, 0, 4, 0, 2, 0, 9}, Request::ReadFifoQueue(1, 0)).status, Status::kMalformedResponse);
  EXPECT_EQ(this->Answer({0x11, 2, 1, 2}, Request::ReportServerId(1)).Data().size(), 2U);
}

TYPED_TEST(EventClient, ALongFileWriteIsCheckedToo) {
  // 120 registers make a 249-byte request: more than the client keeps, so it compares a checksum of it
  std::array<uint16_t, 120> values{};
  for (size_t i = 0; i < values.size(); ++i) {
    values[i] = static_cast<uint16_t>(i * 257);
  }
  const Request request = Request::WriteFileRecord(1, 4, 0, values);
  Bytes pdu(kMaxPduSize);
  pdu.resize(BuildRequest(request, ByteOrder::BigEndian, pdu));
  ASSERT_EQ(pdu.size(), 249U);

  EXPECT_EQ(this->Answer(pdu, request).status, Status::kOk);
  Bytes changed = pdu;
  changed[200] ^= 0x01;
  EXPECT_EQ(this->Answer(changed, request).status, Status::kMalformedResponse);
  changed = pdu;
  changed.pop_back();
  changed.pop_back();
  changed[1] = static_cast<uint8_t>(changed[1] - 2);
  EXPECT_EQ(this->Answer(changed, request).status, Status::kMalformedResponse);

  // Several records in one request, built by hand
  const std::array<uint16_t, 2> two{1, 2};
  Bytes several(kMaxPduSize);
  size_t size = AppendWriteFileRecord(4, 1, two, ByteOrder::BigEndian, several, 0);
  size = AppendWriteFileRecord(4, 5, two, ByteOrder::BigEndian, several, size);
  several.resize(size);
  this->model.file.resize(20);
  EXPECT_EQ(this->Exchange(Request::Pdu(1, several, ReplyKind::kEcho)).status, Status::kOk);
  EXPECT_EQ(this->model.file[6], 2);
}

TYPED_TEST(EventClient, TheFunctionHearsOfEveryEnd) {
  Recorder recorder;
  this->client.SetTimeout(100);

  // A response
  Started started =
      this->client.Start(Request::ReadHoldingRegisters(1, 0, 1), this->tx, 0, &Recorder::OnReply, &recorder);
  const Bytes frame = this->Serve(started.size);
  this->client.Process(ByteView(frame).First(3), 1);
  EXPECT_TRUE(recorder.entries.empty());
  this->client.Process(ByteView(frame).Skip(3), 1);
  ASSERT_EQ(recorder.entries.size(), 1U);
  EXPECT_EQ(recorder.entries[0].id, started.id);
  EXPECT_EQ(recorder.entries[0].status, Status::kOk);
  EXPECT_EQ(recorder.entries[0].pdu, (Bytes{0x03, 0x02, 0, 0}));

  // A timeout
  this->client.Start(Request::ReadHoldingRegisters(1, 0, 1), this->tx, 10, &Recorder::OnReply, &recorder);
  this->client.Process(ByteView(), 109);
  EXPECT_EQ(recorder.entries.size(), 1U);
  this->client.Process(ByteView(), 110);
  ASSERT_EQ(recorder.entries.size(), 2U);
  EXPECT_EQ(recorder.entries[1].status, Status::kTimeout);

  // An abort
  started = this->client.Start(Request::ReadHoldingRegisters(1, 0, 1), this->tx, 200, &Recorder::OnReply, &recorder);
  this->client.Abort();
  EXPECT_EQ(recorder.entries.size(), 2U);  // only from Poll() or Process()
  EXPECT_EQ(this->client.Outstanding(), 1U);
  this->client.Process(ByteView(), 200);
  ASSERT_EQ(recorder.entries.size(), 3U);
  EXPECT_EQ(recorder.entries[2].status, Status::kTransportError);
  EXPECT_EQ(recorder.entries[2].id, started.id);

  // And only once
  this->client.Process(ByteView(), 100000);
  EXPECT_EQ(recorder.entries.size(), 3U);
  EXPECT_EQ(this->client.Outstanding(), 0U);
}

TYPED_TEST(EventClient, TheFunctionCanStartTheNextRequest) {
  struct Chain {
    EventClient<TypeParam> *test;
    int remaining;
    std::vector<uint16_t> values;
    Bytes next_frame;

    static void OnReply(void *context, const Reply &reply) {
      Chain &chain = *static_cast<Chain *>(context);
      ASSERT_EQ(reply.status, Status::kOk);
      chain.values.push_back(reply.Registers()[0]);
      chain.next_frame.clear();
      if (--chain.remaining > 0) {
        chain.Send(static_cast<uint16_t>(chain.values.size()));
      }
    }
    void Send(uint16_t address) {
      const Started started =
          test->client.Start(Request::ReadHoldingRegisters(1, address, 1), test->tx, 0, &Chain::OnReply, this);
      ASSERT_EQ(started.status, Status::kPending);
      next_frame = test->Serve(started.size);
    }
  };
  this->model.holding = {{10, 11, 12, 13}};
  Chain chain{this, 4, {}, {}};
  chain.Send(0);
  while (!chain.next_frame.empty()) {
    const Bytes frame = chain.next_frame;
    this->client.Process(frame, 0);
  }
  EXPECT_EQ(chain.values, (std::vector<uint16_t>{10, 11, 12, 13}));
  EXPECT_EQ(this->client.Outstanding(), 0U);
}

TYPED_TEST(EventClient, ResetForgetsWithoutReporting) {
  Recorder recorder;
  this->client.Start(Request::ReadHoldingRegisters(1, 0, 1), this->tx, 0, &Recorder::OnReply, &recorder);
  this->client.Reset();
  EXPECT_EQ(this->client.Outstanding(), 0U);
  this->client.Process(ByteView(), 100000);
  EXPECT_TRUE(recorder.entries.empty());
  EXPECT_EQ(this->Exchange(Request::ReadHoldingRegisters(1, 0, 1)).status, Status::kOk);
}

TYPED_TEST(EventClient, RegistersInLittleEndianOrder) {
  Client<TypeParam> client(ByteOrder::LittleEndian);
  const Started started = client.Start(Request::ReadHoldingRegisters(1, 0x0102, 1), this->tx, 0);
  const Bytes frame = Frame<TypeParam>(1, started.id, {0x03, 0x02, 0x34, 0x12});
  ByteView in(frame);
  Reply reply;
  ASSERT_TRUE(client.Poll(in, 0, reply));
  ASSERT_EQ(reply.status, Status::kOk);
  EXPECT_EQ(reply.Registers()[0], 0x1234);
}

TYPED_TEST(EventClient, ContextComesBackInTheReply) {
  int tag = 0;
  const Started started = this->client.Start(Request::ReadHoldingRegisters(1, 0, 1), this->tx, 0, nullptr, &tag);
  Reply reply;
  ASSERT_TRUE(this->Poll(this->Serve(started.size), 0, reply));
  EXPECT_EQ(reply.context, &tag);
}

// ---------------------------------------------------------------------------------------------------------------------
// Serial lines: one request at a time
// ---------------------------------------------------------------------------------------------------------------------

TEST_F(RtuEventClient, OneRequestAtATime) {
  const Started first = Start(Request::ReadHoldingRegisters(1, 0, 1));
  ASSERT_EQ(first.status, Status::kPending);
  const Bytes frame = Serve(first.size);

  const Started second = Start(Request::ReadHoldingRegisters(1, 1, 1));
  EXPECT_EQ(second.status, Status::kBusy);
  EXPECT_EQ(second.size, 0U);

  Reply reply;
  ASSERT_TRUE(Poll(frame, 0, reply));
  EXPECT_EQ(Start(Request::ReadHoldingRegisters(1, 1, 1)).status, Status::kPending);
}

TEST_F(RtuEventClient, ABroadcastEndsWithoutAResponse) {
  Recorder recorder;
  const Started started = client.Start(Request::WriteSingleRegister(0, 3, 77), tx, 0, &Recorder::OnReply, &recorder);
  ASSERT_EQ(started.status, Status::kPending);
  EXPECT_GT(started.size, 0U);
  EXPECT_TRUE(Serve(started.size).empty());
  EXPECT_EQ(model.holding[3], 77);

  // Reported like every other request: from Process(), and due at once
  EXPECT_TRUE(recorder.entries.empty());
  uint32_t wait_ms = 99;
  ASSERT_TRUE(client.NextTimeout(0, wait_ms));
  EXPECT_EQ(wait_ms, 0U);
  EXPECT_EQ(Start(Request::WriteSingleRegister(0, 3, 78)).status, Status::kBusy);
  client.Process(ByteView(), 0);
  ASSERT_EQ(recorder.entries.size(), 1U);
  EXPECT_EQ(recorder.entries[0].status, Status::kOk);
  EXPECT_TRUE(recorder.entries[0].pdu.empty());

  // There is no response to read from, whatever the request says it expects
  const Bytes pdu{0x06, 0, 3, 0, 79};
  for (int kind = 0; kind <= static_cast<int>(ReplyKind::kDiagnostics); ++kind) {
    ASSERT_EQ(Start(Request::Pdu(0, pdu, static_cast<ReplyKind>(kind))).status, Status::kPending);
    Reply reply;
    ASSERT_TRUE(Poll({}, 0, reply));
    EXPECT_EQ(reply.status, Status::kOk);
    uint16_t word = 0;
    EXPECT_EQ(reply.ExceptionStatus(), 0);
    EXPECT_FALSE(reply.EventCounter(word, word));
    EXPECT_EQ(reply.Registers().size(), 0U);
    EXPECT_EQ(reply.Bits().size(), 0U);
    EXPECT_TRUE(reply.Data().empty());
  }

  // A read cannot be broadcast, so nobody answers and it times out
  client.SetTimeout(50);
  Start(Request::ReadHoldingRegisters(0, 0, 1), 0);
  Reply reply;
  EXPECT_FALSE(Poll({}, 49, reply));
  ASSERT_TRUE(Poll({}, 50, reply));
  EXPECT_EQ(reply.status, Status::kTimeout);
}

TEST_F(RtuEventClient, IgnoresWhatIsNotTheResponse) {
  client.SetTimeout(100);
  const Started started = Start(Request::ReadHoldingRegisters(1, 0, 1), 0);
  ASSERT_EQ(started.status, Status::kPending);
  Reply reply;
  // Another device's response, a response to another function, and a frame with a bad checksum
  EXPECT_FALSE(Poll(Frame<RtuFraming>(2, 0, {0x03, 0x02, 0, 1}), 1, reply));
  EXPECT_FALSE(Poll(Frame<RtuFraming>(1, 0, {0x04, 0x02, 0, 2}), 1, reply));
  Bytes corrupt = Frame<RtuFraming>(1, 0, {0x03, 0x02, 0, 3});
  corrupt[4] ^= 0xFF;
  EXPECT_FALSE(Poll(corrupt, 1, reply));
  // What is left of the corrupt frame could be the start of another; the silence that follows it says it is not
  EXPECT_FALSE(client.NotifyIdle(1, reply));
  ASSERT_TRUE(Poll(Frame<RtuFraming>(1, 0, {0x03, 0x02, 0, 4}), 1, reply));
  EXPECT_EQ(reply.status, Status::kOk);
  EXPECT_EQ(reply.Registers()[0], 4);
}

TEST_F(RtuEventClient, WhatArrivedBeforeARequestIsNotItsResponse) {
  // The response to a request that timed out arrives late, in pieces, around the start of the next request
  client.SetTimeout(100);
  Start(Request::ReadHoldingRegisters(1, 0, 1), 0);
  Reply reply;
  ASSERT_TRUE(Poll({}, 100, reply));
  const Bytes late = Frame<RtuFraming>(1, 0, {0x03, 0x02, 0xDE, 0xAD});
  EXPECT_FALSE(Poll(Bytes(late.begin(), late.begin() + 4), 101, reply));

  const Started started = Start(Request::ReadHoldingRegisters(1, 0, 1), 102);
  ASSERT_EQ(started.status, Status::kPending);
  ASSERT_TRUE(Poll(Frame<RtuFraming>(1, 0, {0x03, 0x02, 0x00, 0x07}), 103, reply));
  EXPECT_EQ(reply.status, Status::kOk);
  EXPECT_EQ(reply.Registers()[0], 7);
}

TEST_F(RtuEventClient, NotifyIdleFindsAResponseBehindNoise) {
  const Started started = Start(Request::ReadHoldingRegisters(1, 0, 1));
  ASSERT_EQ(started.status, Status::kPending);
  // The noise looks like the start of a long read response, so the decoder waits for the rest of it
  Bytes bytes{0x01, 0x03, 0xF0};
  const Bytes frame = Frame<RtuFraming>(1, 0, {0x03, 0x02, 0x00, 0x2A});
  bytes.insert(bytes.end(), frame.begin(), frame.end());
  Reply reply;
  EXPECT_FALSE(Poll(bytes, 1, reply));
  ASSERT_TRUE(client.NotifyIdle(1, reply));
  EXPECT_EQ(reply.status, Status::kOk);
  EXPECT_EQ(reply.Registers()[0], 0x2A);
  EXPECT_FALSE(client.NotifyIdle(1, reply));

  // Without a response it reports timeouts like Poll()
  client.SetTimeout(10);
  Start(Request::ReadHoldingRegisters(1, 0, 1), 100);
  EXPECT_FALSE(client.NotifyIdle(105, reply));
  ASSERT_TRUE(client.NotifyIdle(110, reply));
  EXPECT_EQ(reply.status, Status::kTimeout);
}

TEST_F(RtuEventClient, AResponseOfUnknownLengthEndsWithItsChecksum) {
  // Nothing tells how long the response to a user-defined function code is; the CRC does
  const Bytes pdu{0x41, 9, 8, 7, 6};
  const Started started = Start(Request::Pdu(1, pdu));
  const Bytes frame = Serve(started.size);
  Reply reply;
  for (size_t i = 0; i + 1 < frame.size(); ++i) {
    ASSERT_FALSE(Poll({frame[i]}, 1, reply)) << i;
  }
  ASSERT_TRUE(Poll({frame.back()}, 1, reply));
  EXPECT_EQ(Bytes(reply.pdu.begin(), reply.pdu.end()), (Bytes{0x41, 6, 7, 8, 9}));
}

TEST(AsciiEventClient, IgnoresWhatIsNotTheResponse) {
  Client<AsciiFraming, 1> client;
  uint8_t tx[AsciiFraming::kMaxAduSize];
  ASSERT_EQ(client.Start(Request::ReadHoldingRegisters(1, 0, 1), tx, 0).status, Status::kPending);
  Reply reply;
  // Another device's response, a response to another function, and a frame with a bad checksum
  Bytes stream = Frame<AsciiFraming>(2, 0, {0x03, 0x02, 0, 1});
  const Bytes other_function = Frame<AsciiFraming>(1, 0, {0x04, 0x02, 0, 2});
  Bytes corrupt = Frame<AsciiFraming>(1, 0, {0x03, 0x02, 0, 3});
  corrupt[corrupt.size() - 3] ^= 0x01;
  stream.insert(stream.end(), other_function.begin(), other_function.end());
  stream.insert(stream.end(), corrupt.begin(), corrupt.end());
  ByteView in(stream);
  EXPECT_FALSE(client.Poll(in, 1, reply));
  const Bytes own = Frame<AsciiFraming>(1, 0, {0x03, 0x02, 0, 4});
  in = ByteView(own);
  ASSERT_TRUE(client.Poll(in, 1, reply));
  EXPECT_EQ(reply.status, Status::kOk);
  EXPECT_EQ(reply.Registers()[0], 4);
}

TEST(AsciiEventClient, OneRequestAtATime) {
  Client<AsciiFraming, 4> client;
  uint8_t tx[AsciiFraming::kMaxAduSize];
  EXPECT_EQ(client.Start(Request::ReadHoldingRegisters(1, 0, 1), tx, 0).status, Status::kPending);
  EXPECT_EQ(tx[0], ':');
  EXPECT_EQ(client.Start(Request::ReadHoldingRegisters(1, 0, 1), tx, 0).status, Status::kBusy);
}

// ---------------------------------------------------------------------------------------------------------------------
// TCP and UDP: several requests at once
// ---------------------------------------------------------------------------------------------------------------------

TEST_F(TcpEventClient, ResponsesMayArriveInAnyOrder) {
  model.holding = {{100, 101, 102, 103}};
  Recorder recorder;
  std::array<Started, 4> started{};
  std::array<Bytes, 4> frames;
  for (uint16_t i = 0; i < 4; ++i) {
    started[i] = client.Start(Request::ReadHoldingRegisters(1, i, 1), tx, 0, &Recorder::OnReply, &recorder);
    ASSERT_EQ(started[i].status, Status::kPending);
    frames[i] = Serve(started[i].size);
  }
  EXPECT_EQ(client.Outstanding(), 4U);
  EXPECT_EQ(Start(Request::ReadHoldingRegisters(1, 0, 1)).status, Status::kBusy);

  // All four responses in one read, out of order, the last one split
  Bytes stream;
  for (const size_t i : {2U, 0U, 3U, 1U}) {
    stream.insert(stream.end(), frames[i].begin(), frames[i].end());
  }
  client.Process(ByteView(stream).First(stream.size() - 1), 1);
  ASSERT_EQ(recorder.entries.size(), 3U);
  EXPECT_EQ(client.Outstanding(), 1U);
  client.Process(ByteView(stream).Skip(stream.size() - 1), 1);
  ASSERT_EQ(recorder.entries.size(), 4U);

  const std::array<size_t, 4> order{2, 0, 3, 1};
  for (size_t i = 0; i < 4; ++i) {
    EXPECT_EQ(recorder.entries[i].id, started[order[i]].id);
    EXPECT_EQ(recorder.entries[i].status, Status::kOk);
    EXPECT_EQ(recorder.entries[i].pdu.back(), 100 + order[i]);
  }
  EXPECT_EQ(client.Outstanding(), 0U);
}

TEST_F(TcpEventClient, TransactionIdsAreUniqueWhileOutstanding) {
  client.SetTimeout(0);
  // One request stays outstanding while the ids of the others go all the way round
  const Started kept = Start(Request::ReadHoldingRegisters(1, 0, 1));
  ASSERT_EQ(kept.status, Status::kPending);
  EXPECT_EQ(tx[0] << 8 | tx[1], kept.id);
  Reply reply;
  for (uint32_t i = 0; i < 70000; ++i) {
    const Started started = Start(Request::ReadHoldingRegisters(1, 0, 1));
    ASSERT_EQ(started.status, Status::kPending);
    ASSERT_NE(started.id, kept.id) << i;
    ASSERT_TRUE(Poll(Frame<MbapFraming>(1, started.id, {0x03, 0x02, 0, 0}), 0, reply));
    ASSERT_EQ(reply.id, started.id);
  }
  ASSERT_TRUE(Poll(Frame<MbapFraming>(1, kept.id, {0x03, 0x02, 0, 5}), 0, reply));
  EXPECT_EQ(reply.id, kept.id);
}

TEST_F(TcpEventClient, EachRequestHasItsOwnDeadline) {
  client.SetTimeout(100);
  const Started first = Start(Request::ReadHoldingRegisters(1, 0, 1), 0);
  client.SetTimeout(30);
  const Started second = Start(Request::ReadHoldingRegisters(1, 0, 1), 10);
  client.SetTimeout(0);
  const Started third = Start(Request::ReadHoldingRegisters(1, 0, 1), 20);

  uint32_t wait_ms = 0;
  ASSERT_TRUE(client.NextTimeout(20, wait_ms));
  EXPECT_EQ(wait_ms, 20U);
  Reply reply;
  EXPECT_FALSE(Poll({}, 39, reply));
  ASSERT_TRUE(Poll({}, 40, reply));
  EXPECT_EQ(reply.id, second.id);
  EXPECT_FALSE(Poll({}, 40, reply));
  ASSERT_TRUE(client.NextTimeout(40, wait_ms));
  EXPECT_EQ(wait_ms, 60U);
  ASSERT_TRUE(Poll({}, 100, reply));
  EXPECT_EQ(reply.id, first.id);
  EXPECT_FALSE(client.NextTimeout(100, wait_ms));
  EXPECT_FALSE(Poll({}, 1000000, reply));
  ASSERT_TRUE(Poll(Frame<MbapFraming>(1, third.id, {0x03, 0x02, 0, 0}), 1000000, reply));
  EXPECT_EQ(reply.id, third.id);
}

TEST_F(TcpEventClient, ALateResponseIsIgnored) {
  client.SetTimeout(100);
  const Started old = Start(Request::ReadHoldingRegisters(1, 0, 1), 0);
  Reply reply;
  ASSERT_TRUE(Poll({}, 100, reply));
  const Started current = Start(Request::ReadHoldingRegisters(1, 0, 1), 100);
  // The stream stays in step: the late response is consumed whole, even split across reads
  const Bytes late = Frame<MbapFraming>(1, old.id, {0x03, 0x02, 0xDE, 0xAD});
  EXPECT_FALSE(Poll(Bytes(late.begin(), late.begin() + 5), 101, reply));
  Bytes rest(late.begin() + 5, late.end());
  const Bytes frame = Frame<MbapFraming>(1, current.id, {0x03, 0x02, 0x00, 0x07});
  rest.insert(rest.end(), frame.begin(), frame.end());
  ASSERT_TRUE(Poll(rest, 102, reply));
  EXPECT_EQ(reply.id, current.id);
  EXPECT_EQ(reply.Registers()[0], 7);
}

TEST_F(TcpEventClient, TheRightTransactionWithTheWrongContentIsMalformed) {
  Started started = Start(Request::ReadHoldingRegisters(1, 0, 1));
  Reply reply;
  ASSERT_TRUE(Poll(Frame<MbapFraming>(2, started.id, {0x03, 0x02, 0, 0}), 0, reply));  // another unit
  EXPECT_EQ(reply.status, Status::kMalformedResponse);
  started = Start(Request::ReadHoldingRegisters(1, 0, 1));
  ASSERT_TRUE(Poll(Frame<MbapFraming>(1, started.id, {0x04, 0x02, 0, 0}), 0, reply));  // another function
  EXPECT_EQ(reply.status, Status::kMalformedResponse);
  started = Start(Request::ReadHoldingRegisters(1, 0, 1));
  ASSERT_TRUE(Poll(Frame<MbapFraming>(1, started.id, {0x84, 0x02}), 0, reply));  // another function's exception
  EXPECT_EQ(reply.status, Status::kMalformedResponse);
  EXPECT_EQ(reply.exception, ExceptionCode::kNone);
}

TEST_F(TcpEventClient, UnitZeroIsADeviceNotABroadcast) {
  const Started started = Start(Request::WriteSingleRegister(0, 3, 77));
  ASSERT_EQ(started.status, Status::kPending);
  Reply reply;
  EXPECT_FALSE(Poll({}, 0, reply));
  ASSERT_TRUE(Poll(Serve(started.size), 0, reply));
  EXPECT_EQ(reply.status, Status::kOk);
  EXPECT_EQ(reply.unit_id, 0);
}

TEST_F(TcpEventClient, AStreamThatIsNotModbusEndsEverything) {
  Recorder recorder;
  client.Start(Request::ReadHoldingRegisters(1, 0, 1), tx, 0, &Recorder::OnReply, &recorder);
  client.Start(Request::ReadHoldingRegisters(1, 1, 1), tx, 0, &Recorder::OnReply, &recorder);
  const Bytes garbage{'H', 'T', 'T', 'P', '/', '1', '.', '1', ' ', '4', '0', '0'};
  client.Process(garbage, 1);
  ASSERT_EQ(recorder.entries.size(), 2U);
  EXPECT_EQ(recorder.entries[0].status, Status::kFramingError);
  EXPECT_EQ(recorder.entries[1].status, Status::kFramingError);
  EXPECT_EQ(client.BytesWanted(), 0U);

  // It stays that way until the connection is replaced
  client.Start(Request::ReadHoldingRegisters(1, 0, 1), tx, 2, &Recorder::OnReply, &recorder);
  client.Process(ByteView(), 2);
  ASSERT_EQ(recorder.entries.size(), 3U);
  EXPECT_EQ(recorder.entries[2].status, Status::kFramingError);

  client.Abort();
  EXPECT_GT(client.BytesWanted(), 0U);
  EXPECT_EQ(Exchange(Request::ReadHoldingRegisters(1, 0, 1)).status, Status::kOk);
}

TEST_F(TcpEventClient, AbortEndsEveryRequestAndDropsHalfAFrame) {
  const Started first = Start(Request::ReadHoldingRegisters(1, 0, 1));
  const Bytes frame = Serve(first.size);
  const Started second = Start(Request::ReadHoldingRegisters(1, 1, 1));
  Reply reply;
  EXPECT_FALSE(Poll(Bytes(frame.begin(), frame.begin() + 9), 0, reply));

  client.Abort(Status::kTimeout);
  ASSERT_TRUE(Poll({}, 0, reply));
  EXPECT_EQ(reply.id, first.id);
  EXPECT_EQ(reply.status, Status::kTimeout);
  ASSERT_TRUE(Poll({}, 0, reply));
  EXPECT_EQ(reply.id, second.id);
  EXPECT_FALSE(Poll({}, 0, reply));

  // A new connection starts with a whole frame
  EXPECT_EQ(Exchange(Request::ReadHoldingRegisters(1, 0, 1)).status, Status::kOk);
}

TEST(EventClientDefaults, PendingRequestsByFraming) {
  uint8_t tx[AsciiFraming::kMaxAduSize];
  Client<MbapFraming> tcp;
  for (int i = 0; i < 8; ++i) {
    EXPECT_EQ(tcp.Start(Request::ReadHoldingRegisters(1, 0, 1), tx, 0).status, Status::kPending);
  }
  EXPECT_EQ(tcp.Start(Request::ReadHoldingRegisters(1, 0, 1), tx, 0).status, Status::kBusy);
  EXPECT_EQ(tcp.GetTimeout(), 1000U);

  Client<RtuFraming> rtu;
  EXPECT_EQ(rtu.Start(Request::ReadHoldingRegisters(1, 0, 1), tx, 0).status, Status::kPending);
  EXPECT_EQ(rtu.Start(Request::ReadHoldingRegisters(1, 0, 1), tx, 0).status, Status::kBusy);
}

TYPED_TEST(EventClient, AReplyGivesOnlyWhatItsRequestAskedFor) {
  uint16_t status_word = 7;
  uint16_t event_count = 7;
  // A reply with registers has no exception status, event counter or identification in it
  Reply reply = this->Exchange(Request::ReadHoldingRegisters(1, 0, 2));
  ASSERT_EQ(reply.status, Status::kOk);
  EXPECT_EQ(reply.Registers().size(), 2U);
  EXPECT_EQ(reply.ExceptionStatus(), 0);
  EXPECT_FALSE(reply.EventCounter(status_word, event_count));
  EXPECT_TRUE(reply.DeviceId().objects.empty());

  reply = this->Exchange(Request::ReadExceptionStatus(1));
  ASSERT_EQ(reply.status, Status::kOk);
  EXPECT_EQ(reply.ExceptionStatus(), 0x6D);
  EXPECT_FALSE(reply.EventCounter(status_word, event_count));
  reply = this->Exchange(Request::GetCommEventCounter(1));
  ASSERT_EQ(reply.status, Status::kOk);
  EXPECT_TRUE(reply.EventCounter(status_word, event_count));
  EXPECT_EQ(status_word, 0);
  EXPECT_EQ(reply.ExceptionStatus(), 0);

  // Nor does a reply that says the device refused
  reply = this->Answer({0x87, 0x04}, Request::ReadExceptionStatus(1));
  ASSERT_EQ(reply.status, Status::kException);
  EXPECT_EQ(reply.ExceptionStatus(), 0);
  reply = this->Answer({0x8B, 0x04}, Request::GetCommEventCounter(1));
  ASSERT_EQ(reply.status, Status::kException);
  EXPECT_FALSE(reply.EventCounter(status_word, event_count));
  reply = this->Answer({0xAB, 0x01}, Request::ReadDeviceIdentification(1));
  ASSERT_EQ(reply.status, Status::kException);
  EXPECT_TRUE(reply.DeviceId().objects.empty());
}

TYPED_TEST(EventClient, RefusesAPduOrABufferOfTheWrongSize) {
  const Bytes pdu(kMaxPduSize + 1, 0x41);
  EXPECT_EQ(this->Start(Request::Pdu(1, ByteView(pdu.data(), kMaxPduSize))).status, Status::kPending);
  this->client.Reset();
  EXPECT_EQ(this->Start(Request::Pdu(1, ByteView(pdu.data(), kMaxPduSize + 1))).status, Status::kInvalidArgument);
  // Room for the PDU alone is not room for its frame
  uint8_t tight[6];
  const Started started = this->client.Start(Request::ReadHoldingRegisters(1, 0, 1), tight, 0);
  EXPECT_EQ(started.size, 0U);
  EXPECT_EQ(started.status, Status::kInvalidArgument);
  EXPECT_EQ(this->client.Outstanding(), 0U);
  EXPECT_EQ(this->Exchange(Request::ReadHoldingRegisters(1, 0, 1)).status, Status::kOk);
}

TEST_F(RtuEventClient, NotifyIdleReportsWhatAbortEnded) {
  ASSERT_EQ(Start(Request::ReadHoldingRegisters(1, 0, 1)).status, Status::kPending);
  client.Abort();
  Reply reply;
  ASSERT_TRUE(client.NotifyIdle(0, reply));
  EXPECT_EQ(reply.status, Status::kTransportError);
  EXPECT_FALSE(client.NotifyIdle(0, reply));
  EXPECT_EQ(client.Outstanding(), 0U);
}

TEST_F(RtuEventClient, AnotherUnitsFrameBehindNoiseIsNotTheResponse) {
  ASSERT_EQ(Start(Request::ReadHoldingRegisters(1, 0, 1)).status, Status::kPending);
  Bytes bytes{0x01, 0x03, 0xF0};  // looks like the start of a long response, so the decoder waits for the rest
  const Bytes other = Frame<RtuFraming>(2, 0, {0x03, 0x02, 0x00, 0x2A});
  bytes.insert(bytes.end(), other.begin(), other.end());
  Reply reply;
  EXPECT_FALSE(Poll(bytes, 1, reply));
  EXPECT_FALSE(client.NotifyIdle(1, reply));  // the silence releases unit 2's frame, which is none of ours
  EXPECT_EQ(client.Outstanding(), 1U);
  ASSERT_TRUE(Poll(Frame<RtuFraming>(1, 0, {0x03, 0x02, 0x00, 0x2B}), 2, reply));
  EXPECT_EQ(reply.status, Status::kOk);
  EXPECT_EQ(reply.Registers()[0], 0x2B);
}

TEST_F(TcpEventClient, NextTimeoutIsTheEarliestDeadlineWhateverTheOrderOfTheRequests) {
  for (const uint32_t timeout_ms : {500U, 100U, 300U}) {
    client.SetTimeout(timeout_ms);
    ASSERT_EQ(Start(Request::ReadHoldingRegisters(1, 0, 1), 0).status, Status::kPending);
  }
  uint32_t wait_ms = 0;
  ASSERT_TRUE(client.NextTimeout(40, wait_ms));
  EXPECT_EQ(wait_ms, 60U);
  Reply reply;
  ASSERT_TRUE(Poll({}, 100, reply));
  EXPECT_EQ(reply.status, Status::kTimeout);
  ASSERT_TRUE(client.NextTimeout(100, wait_ms));
  EXPECT_EQ(wait_ms, 200U);
  // What has ended and has not been reported yet is due at once
  client.Abort();
  ASSERT_TRUE(client.NextTimeout(100, wait_ms));
  EXPECT_EQ(wait_ms, 0U);
  EXPECT_TRUE(Poll({}, 100, reply));
  EXPECT_TRUE(Poll({}, 100, reply));
  EXPECT_FALSE(Poll({}, 100, reply));
  EXPECT_FALSE(client.NextTimeout(100, wait_ms));
}
