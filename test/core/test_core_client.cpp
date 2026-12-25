#include <cstdint>
#include <gtest/gtest.h>
#include <vector>
#include "super_modbus/core/core.hpp"

using namespace supermb;        // NOLINT(google-build-using-namespace)
using namespace supermb::core;  // NOLINT(google-build-using-namespace)

namespace {

using Bytes = std::vector<uint8_t>;
constexpr ByteOrder kBig = ByteOrder::BigEndian;

}  // namespace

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
