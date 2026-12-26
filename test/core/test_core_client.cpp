#include <cstdint>
#include <functional>
#include <gtest/gtest.h>
#include <vector>
#include "../support/padded.hpp"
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

TEST(CoreBuilders, ABufferOneByteShortGivesNoRequest) {
  const uint16_t values[3] = {1, 2, 3};
  const bool bits[9] = {true, false, true};
  const FileRecordRef records[2] = {{4, 1, 2}, {3, 9, 2}};
  const uint8_t data[2] = {0xA5, 0x37};
  struct Builder {
    const char *name;
    std::function<size_t(ByteSpan)> build;
    size_t size;
  };
  const std::vector<Builder> builders = {
      {"no arguments", [](ByteSpan out) { return BuildSimpleRequest(FunctionCode::kReadExceptionStatus, out); }, 1},
      {"read", [](ByteSpan out) { return BuildReadRequest(FunctionCode::kReadHR, 0, 1, kBig, out); }, 5},
      {"write single register", [](ByteSpan out) { return BuildWriteSingleRegister(1, 2, kBig, out); }, 5},
      {"write single coil", [](ByteSpan out) { return BuildWriteSingleCoil(1, true, kBig, out); }, 5},
      {"write registers", [&](ByteSpan out) { return BuildWriteMultipleRegisters(0, values, kBig, out); }, 12},
      {"write coils", [&](ByteSpan out) { return BuildWriteMultipleCoils(0, bits, kBig, out); }, 8},
      {"mask write", [](ByteSpan out) { return BuildMaskWriteRegister(0, 1, 2, kBig, out); }, 7},
      {"read/write", [&](ByteSpan out) { return BuildReadWriteRegisters(0, 1, 0, values, kBig, out); }, 16},
      {"read fifo", [](ByteSpan out) { return BuildReadFifo(0, kBig, out); }, 3},
      {"diagnostics", [&](ByteSpan out) { return BuildDiagnostics(0, data, kBig, out); }, 5},
      {"read file records", [&](ByteSpan out) { return BuildReadFileRecords(records, kBig, out); }, 16},
      {"write file record", [&](ByteSpan out) { return AppendWriteFileRecord(4, 1, values, kBig, out, 0); }, 15},
      {"read device identification", [](ByteSpan out) { return BuildReadDeviceId(DeviceIdCode::kBasic, 0, out); }, 4},
  };
  for (const Builder &builder : builders) {
    uint8_t out[kMaxPduSize];
    EXPECT_EQ(builder.build(ByteSpan(out, builder.size)), builder.size) << builder.name;
    EXPECT_EQ(builder.build(ByteSpan(out, builder.size - 1)), 0U) << builder.name;
    EXPECT_EQ(builder.build(ByteSpan()), 0U) << builder.name;
  }
}

TEST(CoreBuilders, DiagnosticsAndFileRequestsKeepToThePduSize) {
  uint8_t out[kMaxPduSize + 10];
  const std::vector<uint8_t> data(251);
  EXPECT_EQ(BuildDiagnostics(1, ByteView(data.data(), 250), kBig, out), 253U);
  EXPECT_EQ(BuildDiagnostics(1, ByteView(data.data(), 251), kBig, out), 0U);

  // A file read: at most 35 references, each of at most 125 registers, and the response has to fit as well
  std::vector<FileRecordRef> records(36, FileRecordRef{4, 1, 1});
  EXPECT_EQ(BuildReadFileRecords(Span<const FileRecordRef>(), kBig, out), 0U);
  EXPECT_EQ(BuildReadFileRecords(Span<const FileRecordRef>(records.data(), 35), kBig, out), 247U);
  EXPECT_EQ(BuildReadFileRecords(Span<const FileRecordRef>(records.data(), 36), kBig, out), 0U);
  records[0].length = 121;  // answered with 2 + 242 bytes of the 245 a response may carry
  EXPECT_EQ(BuildReadFileRecords(Span<const FileRecordRef>(records.data(), 1), kBig, out), 9U);
  EXPECT_EQ(BuildReadFileRecords(Span<const FileRecordRef>(records.data(), 2), kBig, out), 0U);  // 248 bytes
  records[0].length = 126;
  EXPECT_EQ(BuildReadFileRecords(Span<const FileRecordRef>(records.data(), 1), kBig, out), 0U);

  // A file write: records are appended until 251 bytes are used
  const std::vector<uint16_t> values(123, 0x1234);
  EXPECT_EQ(AppendWriteFileRecord(4, 1, Span<const uint16_t>(values.data(), 122), kBig, out, 0), 253U);
  EXPECT_EQ(AppendWriteFileRecord(4, 1, Span<const uint16_t>(values.data(), 123), kBig, out, 0), 0U);
  size_t size = AppendWriteFileRecord(4, 1, Span<const uint16_t>(values.data(), 100), kBig, out, 0);
  ASSERT_EQ(size, 209U);
  size = AppendWriteFileRecord(4, 2, Span<const uint16_t>(values.data(), 18), kBig, out, size);
  ASSERT_EQ(size, 252U);
  EXPECT_EQ(out[1], 250);  // the byte count covers both records
  EXPECT_EQ(AppendWriteFileRecord(4, 3, Span<const uint16_t>(), kBig, out, size), 0U);
}

TEST(CoreParsers, AWriteResponseRepeatsAsMuchOfTheRequestAsItsFunctionCodeSays) {
  // Writes of several values repeat address and quantity, the first five bytes
  const Bytes write{0x10, 0, 1, 0, 2, 4, 0, 10, 0, 20};
  EXPECT_EQ(ParseWriteEcho(Bytes{0x10, 0, 1, 0, 2}, write), Status::kOk);
  EXPECT_EQ(ParseWriteEcho(write, write), Status::kMalformedResponse);
  EXPECT_EQ(ParseWriteEcho(Bytes{0x10, 0, 1, 0}, write), Status::kMalformedResponse);
  EXPECT_EQ(ParseWriteEcho(Bytes{0x10, 0, 1, 0, 2}, Bytes{0x10, 0, 1, 0}), Status::kMalformedResponse);
  // Mask Write and Write File Record repeat all of it
  const Bytes mask{0x16, 0, 4, 0, 0xF2, 0, 0x25};
  EXPECT_EQ(ParseWriteEcho(mask, mask), Status::kOk);
  EXPECT_EQ(ParseWriteEcho(Bytes{0x16, 0, 4, 0, 0xF2}, mask), Status::kMalformedResponse);
  EXPECT_EQ(ParseWriteEcho(Bytes{0x16, 0, 4, 0, 0xF2, 0, 0x26}, mask), Status::kMalformedResponse);
  const Bytes file{0x15, 0x09, 0x06, 0, 4, 0, 7, 0, 1, 0x06, 0xAF};
  EXPECT_EQ(ParseWriteEcho(file, file), Status::kOk);
  EXPECT_EQ(ParseWriteEcho(Bytes(file.begin(), file.end() - 1), file), Status::kMalformedResponse);
}

TEST(CoreParsers, AFifoResponseHasToAddUp) {
  const auto fifo = [](uint16_t byte_count, uint16_t count, size_t registers) {
    return supermb::test::Padded({0x18, static_cast<uint8_t>(byte_count >> 8), static_cast<uint8_t>(byte_count & 0xFF),
                                  static_cast<uint8_t>(count >> 8), static_cast<uint8_t>(count & 0xFF)},
                                 5 + 2 * registers, 0x11);
  };
  RegisterView registers;
  const Bytes full = fifo(64, 31, 31);  // the most a queue may hold. The registers are read where they lie.
  ASSERT_EQ(ParseFifo(full, kBig, registers), Status::kOk);
  EXPECT_EQ(registers.size(), 31U);
  EXPECT_EQ(registers[30], 0x1111);
  const Bytes empty = fifo(2, 0, 0);
  ASSERT_EQ(ParseFifo(empty, kBig, registers), Status::kOk);
  EXPECT_EQ(registers.size(), 0U);
  EXPECT_EQ(ParseFifo(fifo(66, 32, 32), kBig, registers), Status::kMalformedResponse) << "32 registers";
  EXPECT_EQ(ParseFifo(fifo(6, 3, 2), kBig, registers), Status::kMalformedResponse) << "byte count against count";
  EXPECT_EQ(ParseFifo(fifo(6, 2, 3), kBig, registers), Status::kMalformedResponse) << "longer than its byte count";
  EXPECT_EQ(ParseFifo(fifo(6, 2, 1), kBig, registers), Status::kMalformedResponse) << "shorter than its byte count";
  EXPECT_EQ(ParseFifo(Bytes{0x18, 0, 2, 0}, kBig, registers), Status::kMalformedResponse);
}

TEST(CoreParsers, ADeviceIdentificationHeaderIsCheckedFieldByField) {
  const Bytes good{0x2B, 0x0E, 0x01, 0x81, 0x00, 0x00, 0x01, 0x00, 0x02, 'a', 'b'};
  DeviceId id;
  ASSERT_EQ(ParseDeviceId(good, id), Status::kOk);
  EXPECT_EQ(id.object_count, 1);
  const auto with = [&](size_t index, uint8_t value) {
    Bytes pdu = good;
    pdu[index] = value;
    return pdu;
  };
  EXPECT_EQ(ParseDeviceId(with(0, 0x2C), id), Status::kMalformedResponse) << "function code";
  EXPECT_EQ(ParseDeviceId(with(1, 0x0D), id), Status::kMalformedResponse) << "MEI type";
  EXPECT_EQ(ParseDeviceId(with(2, 0x00), id), Status::kMalformedResponse) << "read code 0";
  EXPECT_EQ(ParseDeviceId(with(2, 0x05), id), Status::kMalformedResponse) << "read code 5";
  EXPECT_EQ(ParseDeviceId(with(4, 0x01), id), Status::kMalformedResponse) << "more follows is 00 or FF";
  EXPECT_EQ(ParseDeviceId(with(4, 0xFF), id), Status::kOk);
  EXPECT_EQ(ParseDeviceId(with(6, 0x02), id), Status::kMalformedResponse) << "two objects announced, one there";
  EXPECT_EQ(ParseDeviceId(with(8, 0x03), id), Status::kMalformedResponse) << "object longer than the response";
  EXPECT_EQ(ParseDeviceId(Bytes(good.begin(), good.begin() + 6), id), Status::kMalformedResponse) << "header cut short";

  // Next() stops at an object that is not all there, also in a list that nobody checked
  const Bytes cut{0x00, 0x05, 'a'};
  DeviceId unchecked;
  unchecked.objects = ByteView(cut.data(), cut.size());
  uint8_t object_id = 0xEE;
  ByteView value;
  EXPECT_FALSE(unchecked.Next(object_id, value));
  unchecked.objects = ByteView(cut.data(), 1);
  EXPECT_FALSE(unchecked.Next(object_id, value));
  EXPECT_EQ(object_id, 0xEE);
}

TEST(CorePdu, AFifoResponseSaysHowLongItIsInItsFirstThreeBytes) {
  const Bytes response{0x18, 0x00, 0x06, 0x00, 0x02, 0x01, 0xB8, 0x12, 0x84};
  PduLength length = DeterminePduLength(Direction::kResponse, ByteView(), kBig);
  EXPECT_EQ(length.kind, PduLength::kNeedMore);
  EXPECT_EQ(length.size, 1U);
  for (size_t size = 1; size < 3; ++size) {
    length = DeterminePduLength(Direction::kResponse, ByteView(response.data(), size), kBig);
    EXPECT_EQ(length.kind, PduLength::kNeedMore) << size;
    EXPECT_EQ(length.size, 3U) << size;
  }
  for (size_t size = 3; size <= response.size(); ++size) {
    length = DeterminePduLength(Direction::kResponse, ByteView(response.data(), size), kBig);
    EXPECT_EQ(length.kind, PduLength::kKnown) << size;
    EXPECT_EQ(length.size, response.size()) << size;
  }
  length = DeterminePduLength(Direction::kRequest, ByteView(response.data(), 1), kBig);
  EXPECT_EQ(length.kind, PduLength::kKnown);
  EXPECT_EQ(length.size, 3U);
}
