#include <cstdint>
#include <gtest/gtest.h>
#include <vector>
#include "super_modbus/core/core.hpp"

using namespace supermb;        // NOLINT(google-build-using-namespace)
using namespace supermb::core;  // NOLINT(google-build-using-namespace)

namespace {

using Bytes = std::vector<uint8_t>;
constexpr ByteOrder kBig = ByteOrder::BigEndian;

template <typename Framing>
Bytes Frame(uint8_t unit_id, uint16_t transaction_id, const Bytes &pdu) {
  Bytes out(Framing::kMaxAduSize);
  out.resize(Framing::Encode(Adu(unit_id, transaction_id, pdu), out));
  return out;
}

template <typename Framing>
class CoreClient : public ::testing::Test {
 protected:
  void Begin(uint32_t now_ms, uint32_t timeout_ms, uint16_t transaction_id = 7) {
    const Bytes pdu{0x03, 0x00, 0x00, 0x00, 0x01};
    ASSERT_GT(client.Begin(Adu(1, transaction_id, pdu), tx, now_ms, timeout_ms), 0U);
  }
  Status Receive(const Bytes &bytes, uint32_t now_ms) {
    ByteView in(bytes);
    return client.Poll(in, now_ms);
  }
  static Bytes Reply(uint8_t unit_id, const Bytes &pdu) { return Frame<Framing>(unit_id, 7, pdu); }

  ClientSession<Framing> client;
  uint8_t tx[Framing::kMaxAduSize]{};
};

using Framings = ::testing::Types<RtuFraming, AsciiFraming, MbapFraming>;
TYPED_TEST_SUITE(CoreClient, Framings);

}  // namespace

TYPED_TEST(CoreClient, CompletesByteByByte) {
  this->Begin(0, 100);
  const Bytes frame = this->Reply(1, {0x03, 0x02, 0x12, 0x34});
  for (size_t i = 0; i + 1 < frame.size(); ++i) {
    ASSERT_EQ(this->Receive({frame[i]}, 1), Status::kPending);
  }
  ASSERT_EQ(this->Receive({frame.back()}, 1), Status::kOk);
  RegisterView registers;
  ASSERT_EQ(ParseRegisters(this->client.Response(), 1, kBig, registers), Status::kOk);
  EXPECT_EQ(registers[0], 0x1234);
}

TYPED_TEST(CoreClient, ReportsExceptions) {
  // 5 (acknowledge) is an exception like any other: the device has not completed the request
  for (uint8_t code : {1, 2, 3, 4, 5, 6, 10, 11}) {
    this->Begin(0, 100);
    EXPECT_EQ(this->Receive(this->Reply(1, {0x83, code}), 1), Status::kException);
    EXPECT_EQ(static_cast<uint8_t>(this->client.Exception()), code);
  }
}

TYPED_TEST(CoreClient, TimesOutAcrossClockWraparound) {
  this->Begin(0xFFFFFFF0U, 100);
  EXPECT_EQ(this->Receive({}, 0xFFFFFFFFU), Status::kPending);
  EXPECT_EQ(this->Receive({}, 83), Status::kPending);
  EXPECT_EQ(this->Receive({}, 84), Status::kTimeout);
}

TYPED_TEST(CoreClient, ZeroTimeoutWaitsForever) {
  this->Begin(0, 0);
  EXPECT_EQ(this->Receive({}, 0xFFFFFFFFU), Status::kPending);
}

TYPED_TEST(CoreClient, IgnoresRepliesToOtherRequests) {
  this->Begin(0, 100);
  EXPECT_EQ(this->Receive(this->Reply(2, {0x03, 0x02, 0xBA, 0xD0}), 1), Status::kPending);
  EXPECT_EQ(this->Receive(this->Reply(1, {0x04, 0x02, 0xBA, 0xD0}), 1), Status::kPending);
  EXPECT_EQ(this->Receive(this->Reply(1, {0x03, 0x02, 0x12, 0x34}), 1), Status::kOk);
}

TYPED_TEST(CoreClient, RejectsRequestsThatCannotBeEncoded) {
  EXPECT_EQ(this->client.Begin(Adu(1, 1, ByteView()), this->tx, 0, 100), 0U);
  EXPECT_EQ(this->client.GetStatus(), Status::kInvalidArgument);
}

TEST(CoreMbapClient, IgnoresLateReplyToAnEarlierTransaction) {
  ClientSession<MbapFraming> client;
  uint8_t tx[MbapFraming::kMaxAduSize];
  const Bytes request{0x03, 0x00, 0x00, 0x00, 0x01};
  client.Begin(Adu(1, 1, request), tx, 0, 10);
  ByteView none;
  ASSERT_EQ(client.Poll(none, 10), Status::kTimeout);

  client.Begin(Adu(1, 2, request), tx, 10, 10);
  const Bytes late = Frame<MbapFraming>(1, 1, {0x03, 0x02, 0xBA, 0xD0});
  const Bytes current = Frame<MbapFraming>(1, 2, {0x03, 0x02, 0x12, 0x34});
  ByteView in(late);
  EXPECT_EQ(client.Poll(in, 11), Status::kPending);
  in = ByteView(current);
  EXPECT_EQ(client.Poll(in, 11), Status::kOk);
  EXPECT_EQ(client.Response()[2], 0x12);
}

TEST(CoreMbapClient, ReportsBrokenStream) {
  ClientSession<MbapFraming> client;
  uint8_t tx[MbapFraming::kMaxAduSize];
  client.Begin(Adu(1, 1, Bytes{0x07}), tx, 0, 10);
  const Bytes junk(20, 0x55);
  ByteView in(junk);
  EXPECT_EQ(client.Poll(in, 1), Status::kFramingError);
}

TEST(CoreClientBroadcast, CompletesAtOnceOnSerialLinesOnly) {
  const Bytes write{0x06, 0x00, 0x01, 0x00, 0x03};
  uint8_t tx[AsciiFraming::kMaxAduSize];
  ClientSession<RtuFraming> rtu;
  rtu.Begin(Adu(0, 0, write), tx, 0, 10);
  EXPECT_EQ(rtu.GetStatus(), Status::kOk);
  EXPECT_TRUE(rtu.Response().empty());

  // Unit 0 over TCP addresses the device at the other end of the connection, and it answers
  ClientSession<MbapFraming> tcp;
  tcp.Begin(Adu(0, 1, write), tx, 0, 10);
  EXPECT_EQ(tcp.GetStatus(), Status::kPending);
}

TEST(CoreBuilders, EnforceProtocolLimits) {
  uint8_t out[kMaxPduSize];
  const std::vector<uint16_t> values(200);
  const auto registers = [&](size_t count) { return Span<const uint16_t>(values.data(), count); };
  EXPECT_EQ(BuildReadRequest(FunctionCode::kReadHR, 0, 125, kBig, out), 5U);
  EXPECT_EQ(BuildReadRequest(FunctionCode::kReadHR, 0, 126, kBig, out), 0U);
  EXPECT_EQ(BuildReadRequest(FunctionCode::kReadHR, 0, 0, kBig, out), 0U);
  EXPECT_EQ(BuildReadRequest(FunctionCode::kReadHR, 0xFFFF, 1, kBig, out), 5U);
  EXPECT_EQ(BuildReadRequest(FunctionCode::kReadHR, 0xFFFF, 2, kBig, out), 0U);
  EXPECT_EQ(BuildReadRequest(FunctionCode::kReadCoils, 0, 2000, kBig, out), 5U);
  EXPECT_EQ(BuildReadRequest(FunctionCode::kReadCoils, 0, 2001, kBig, out), 0U);
  EXPECT_EQ(BuildWriteMultipleRegisters(0, registers(123), kBig, out), 252U);
  EXPECT_EQ(BuildWriteMultipleRegisters(0, registers(124), kBig, out), 0U);
  EXPECT_EQ(BuildReadWriteRegisters(0, 1, 0, registers(121), kBig, out), 252U);
  EXPECT_EQ(BuildReadWriteRegisters(0, 1, 0, registers(122), kBig, out), 0U);
  EXPECT_EQ(BuildWriteMultipleRegisters(0, registers(10), kBig, ByteSpan(out, 25)), 0U);  // buffer too small
}

TEST(CoreParsers, RejectInconsistentResponses) {
  RegisterView registers;
  BitView bits;
  EXPECT_EQ(ParseRegisters(Bytes{0x03, 0x02, 0, 1}, 1, kBig, registers), Status::kOk);
  EXPECT_EQ(ParseRegisters(Bytes{0x03, 0x02, 0, 1}, 2, kBig, registers), Status::kMalformedResponse);
  EXPECT_EQ(ParseRegisters(Bytes{0x03, 0x04, 0, 1}, 2, kBig, registers), Status::kMalformedResponse);
  EXPECT_EQ(ParseRegisters(Bytes{0x03}, 1, kBig, registers), Status::kMalformedResponse);
  EXPECT_EQ(ParseBits(Bytes{0x01, 0x01, 0xFF}, 9, bits), Status::kMalformedResponse);
  EXPECT_EQ(ParseFifo(Bytes{0x18, 0, 6, 0, 1, 0, 1, 0, 2}, kBig, registers), Status::kMalformedResponse);
  EXPECT_EQ(ParseWriteEcho(Bytes{0x06, 0, 1, 0, 3}, Bytes{0x06, 0, 1, 0, 3}), Status::kOk);
  EXPECT_EQ(ParseWriteEcho(Bytes{0x06, 0, 1, 0, 4}, Bytes{0x06, 0, 1, 0, 3}), Status::kMalformedResponse);
}
