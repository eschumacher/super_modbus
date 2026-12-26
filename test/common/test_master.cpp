// Every master operation over every protocol: what goes out, what comes back, and each way a response can be wrong.
#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <gtest/gtest.h>
#include <limits>
#include <thread>
#include <map>
#include <string>
#include <tuple>
#include <vector>
#include "../support/padded.hpp"
#include "../support/test_support.hpp"

using namespace supermb;        // NOLINT(google-build-using-namespace)
using namespace supermb::test;  // NOLINT(google-build-using-namespace)
using core::Status;

namespace {

constexpr uint8_t kUnit = 1;

/** @brief One master call with the request it must send and the responses it must and must not accept. */
struct Operation {
  std::string name;
  /** Makes the call. Returns how it ended; if it reported success, also checks the value it returned. */
  std::function<Result<void>(MasterBase &)> call;
  Bytes request;
  Bytes response;
  /** Well-framed responses that do not answer the request. */
  std::vector<Bytes> malformed;
};

template <typename T>
Result<void> Check(const Result<T> &actual, const T &expected) {
  if (actual.has_value()) {
    EXPECT_EQ(*actual, expected);
  }
  return actual;
}

/** @brief A Read Device Identification response: the header, then each object with its number and length. */
Bytes DeviceIdResponse(uint8_t code, uint8_t conformity, uint8_t more_follows, uint8_t next,
                       const std::vector<std::pair<uint8_t, std::string>> &objects) {
  Bytes pdu{0x2B, 0x0E, code, conformity, more_follows, next, static_cast<uint8_t>(objects.size())};
  for (const auto &object : objects) {
    pdu.push_back(object.first);
    pdu.push_back(static_cast<uint8_t>(object.second.size()));
    pdu.insert(pdu.end(), object.second.begin(), object.second.end());
  }
  return pdu;
}

// Requests and responses are the examples of the Modbus Application Protocol Specification V1.1b3
const std::vector<Operation> &Operations() {
  static const std::vector<Operation> operations{
      {"ReadCoils",
       [](MasterBase &m) {
         return Check(m.ReadCoils(kUnit, 0x13, 0x13),
                      std::vector<bool>{true, false, true, true, false, false, true, true, true, true, false, true,
                                        false, true, true, false, true, false, true});
       },
       {0x01, 0x00, 0x13, 0x00, 0x13},
       {0x01, 0x03, 0xCD, 0x6B, 0x05},
       {{0x01},
        {0x01, 0x00},
        {0x01, 0x02, 0xCD, 0x6B},
        {0x01, 0x04, 0xCD, 0x6B, 0x05, 0x00},
        {0x01, 0x03, 0xCD, 0x6B}}},
      {"ReadDiscreteInputs",
       [](MasterBase &m) {
         return Check(m.ReadDiscreteInputs(kUnit, 0xC4, 10),
                      std::vector<bool>{false, false, true, true, false, true, false, true, true, true});
       },
       {0x02, 0x00, 0xC4, 0x00, 0x0A},
       {0x02, 0x02, 0xAC, 0x03},
       {{0x02}, {0x02, 0x01, 0xAC}, {0x02, 0x03, 0xAC, 0x03, 0x00}}},
      {"ReadHoldingRegisters",
       [](MasterBase &m) {
         return Check(m.ReadHoldingRegisters(kUnit, 0x6B, 3), std::vector<uint16_t>{0x022B, 0x0000, 0x0064});
       },
       {0x03, 0x00, 0x6B, 0x00, 0x03},
       {0x03, 0x06, 0x02, 0x2B, 0x00, 0x00, 0x00, 0x64},
       {{0x03},
        {0x03, 0x00},
        {0x03, 0x04, 0x02, 0x2B, 0x00, 0x00},
        {0x03, 0x08, 0x02, 0x2B, 0x00, 0x00, 0x00, 0x64, 0x00, 0x00},
        {0x03, 0x06, 0x02, 0x2B, 0x00, 0x00, 0x00},
        {0x03, 0x05, 0x02, 0x2B, 0x00, 0x00, 0x00}}},
      {"ReadInputRegisters",
       [](MasterBase &m) { return Check(m.ReadInputRegisters(kUnit, 8, 1), std::vector<uint16_t>{0x000A}); },
       {0x04, 0x00, 0x08, 0x00, 0x01},
       {0x04, 0x02, 0x00, 0x0A},
       {{0x04}, {0x04, 0x01, 0x0A}, {0x04, 0x04, 0x00, 0x0A, 0x00, 0x0B}}},
      {"WriteSingleCoil",
       [](MasterBase &m) { return m.WriteSingleCoil(kUnit, 0xAC, true); },
       {0x05, 0x00, 0xAC, 0xFF, 0x00},
       {0x05, 0x00, 0xAC, 0xFF, 0x00},
       {{0x05}, {0x05, 0x00, 0xAC, 0x00, 0x00}, {0x05, 0x00, 0xAD, 0xFF, 0x00}, {0x05, 0x00, 0xAC, 0xFF}}},
      {"WriteSingleRegister",
       [](MasterBase &m) { return m.WriteSingleRegister(kUnit, 1, 3); },
       {0x06, 0x00, 0x01, 0x00, 0x03},
       {0x06, 0x00, 0x01, 0x00, 0x03},
       {{0x06}, {0x06, 0x00, 0x01, 0x00, 0x04}, {0x06, 0x00, 0x02, 0x00, 0x03}, {0x06, 0x00, 0x01, 0x00, 0x03, 0x00}}},
      {"ReadExceptionStatus",
       [](MasterBase &m) { return Check(m.ReadExceptionStatus(kUnit), uint8_t{0x6D}); },
       {0x07},
       {0x07, 0x6D},
       {{0x07}, {0x07, 0x6D, 0x00}}},
      {"Diagnostics",
       [](MasterBase &m) {
         return Check(m.Diagnostics(kUnit, 0, std::array<uint8_t, 2>{0xA5, 0x37}), Bytes{0xA5, 0x37});
       },
       {0x08, 0x00, 0x00, 0xA5, 0x37},
       {0x08, 0x00, 0x00, 0xA5, 0x37},
       {{0x08}, {0x08, 0x00}, {0x08, 0x00, 0x01, 0xA5, 0x37}}},
      {"GetComEventCounter",
       [](MasterBase &m) {
         return Check(m.GetComEventCounter(kUnit), std::make_pair(uint8_t{0xFF}, uint16_t{0x0108}));
       },
       {0x0B},
       {0x0B, 0xFF, 0xFF, 0x01, 0x08},
       {{0x0B}, {0x0B, 0xFF, 0xFF, 0x01}, {0x0B, 0xFF, 0xFF, 0x01, 0x08, 0x00}}},
      {"GetComEventLog",
       [](MasterBase &m) {
         return Check(m.GetComEventLog(kUnit), Bytes{0x00, 0x00, 0x01, 0x08, 0x01, 0x21, 0x20, 0x00});
       },
       {0x0C},
       {0x0C, 0x08, 0x00, 0x00, 0x01, 0x08, 0x01, 0x21, 0x20, 0x00},
       {{0x0C}, {0x0C, 0x00}, {0x0C, 0x05, 0x00, 0x00, 0x01, 0x08, 0x01}, {0x0C, 0x08, 0x00, 0x00, 0x01, 0x08, 0x01}}},
      {"WriteMultipleCoils",
       [](MasterBase &m) {
         return m.WriteMultipleCoils(
             kUnit, 0x13, std::array<bool, 10>{true, false, true, true, false, false, true, true, true, false});
       },
       {0x0F, 0x00, 0x13, 0x00, 0x0A, 0x02, 0xCD, 0x01},
       {0x0F, 0x00, 0x13, 0x00, 0x0A},
       {{0x0F}, {0x0F, 0x00, 0x13, 0x00, 0x0B}, {0x0F, 0x00, 0x14, 0x00, 0x0A}, {0x0F, 0x00, 0x13, 0x00}}},
      {"WriteMultipleRegisters",
       [](MasterBase &m) { return m.WriteMultipleRegisters(kUnit, 1, std::array<uint16_t, 2>{0x000A, 0x0102}); },
       {0x10, 0x00, 0x01, 0x00, 0x02, 0x04, 0x00, 0x0A, 0x01, 0x02},
       {0x10, 0x00, 0x01, 0x00, 0x02},
       {{0x10}, {0x10, 0x00, 0x01, 0x00, 0x01}, {0x10, 0x00, 0x00, 0x00, 0x02}, {0x10, 0x00, 0x01, 0x00, 0x02, 0x04}}},
      {"ReportSlaveID",
       [](MasterBase &m) { return Check(m.ReportSlaveID(kUnit), Bytes{0x2A, 0xFF}); },
       {0x11},
       {0x11, 0x02, 0x2A, 0xFF},
       {{0x11}, {0x11, 0x03, 0x2A, 0xFF}, {0x11, 0x01, 0x2A, 0xFF}}},
      {"ReadFileRecord",
       [](MasterBase &m) {
         const std::vector<std::tuple<uint16_t, uint16_t, uint16_t>> records{{4, 1, 2}, {3, 9, 2}};
         return Check(m.ReadFileRecord(kUnit, records),
                      FileRecordMap{{{4, 1}, {0x0DFE, 0x0020}}, {{3, 9}, {0x33CD, 0x0040}}});
       },
       {0x14, 0x0E, 0x06, 0x00, 0x04, 0x00, 0x01, 0x00, 0x02, 0x06, 0x00, 0x03, 0x00, 0x09, 0x00, 0x02},
       {0x14, 0x0C, 0x05, 0x06, 0x0D, 0xFE, 0x00, 0x20, 0x05, 0x06, 0x33, 0xCD, 0x00, 0x40},
       {{0x14},
        {0x14, 0x00},
        {0x14, 0x06, 0x05, 0x06, 0x0D, 0xFE, 0x00, 0x20},                                      // second record missing
        {0x14, 0x0C, 0x05, 0x07, 0x0D, 0xFE, 0x00, 0x20, 0x05, 0x06, 0x33, 0xCD, 0x00, 0x40},  // reference type
        {0x14, 0x0C, 0x03, 0x06, 0x0D, 0xFE, 0x07, 0x06, 0x00, 0x20, 0x33, 0xCD, 0x00, 0x40},  // record lengths
        {0x14, 0x0E, 0x05, 0x06, 0x0D, 0xFE, 0x00, 0x20, 0x05, 0x06, 0x33, 0xCD, 0x00, 0x40, 0x00, 0x00},
        {0x14, 0x0C, 0x05, 0x06, 0x0D, 0xFE, 0x00, 0x20, 0x05, 0x06, 0x33, 0xCD, 0x00}}},
      {"WriteFileRecord",
       [](MasterBase &m) {
         const std::vector<std::tuple<uint16_t, uint16_t, std::vector<uint16_t>>> records{
             {4, 7, {0x06AF, 0x04BE, 0x100D}}};
         return m.WriteFileRecord(kUnit, records);
       },
       {0x15, 0x0D, 0x06, 0x00, 0x04, 0x00, 0x07, 0x00, 0x03, 0x06, 0xAF, 0x04, 0xBE, 0x10, 0x0D},
       {0x15, 0x0D, 0x06, 0x00, 0x04, 0x00, 0x07, 0x00, 0x03, 0x06, 0xAF, 0x04, 0xBE, 0x10, 0x0D},
       {{0x15},
        {0x15, 0x00},
        {0x15, 0x0D, 0x06, 0x00, 0x04, 0x00, 0x07, 0x00, 0x03, 0x06, 0xAF, 0x04, 0xBE, 0x10, 0x0E},
        {0x15, 0x0B, 0x06, 0x00, 0x04, 0x00, 0x07, 0x00, 0x02, 0x06, 0xAF, 0x04, 0xBE}}},
      {"MaskWriteRegister",
       [](MasterBase &m) { return m.MaskWriteRegister(kUnit, 4, 0x00F2, 0x0025); },
       {0x16, 0x00, 0x04, 0x00, 0xF2, 0x00, 0x25},
       {0x16, 0x00, 0x04, 0x00, 0xF2, 0x00, 0x25},
       {{0x16}, {0x16, 0x00, 0x04, 0x00, 0xF2, 0x00, 0x26}, {0x16, 0x00, 0x04, 0x00, 0xF2}}},
      {"ReadWriteMultipleRegisters",
       [](MasterBase &m) {
         return Check(m.ReadWriteMultipleRegisters(kUnit, 3, 6, 14, std::array<uint16_t, 3>{0x00FF, 0x00FF, 0x00FF}),
                      std::vector<uint16_t>{0x00FE, 0x0ACD, 0x0001, 0x0003, 0x000D, 0x00FF});
       },
       {0x17, 0x00, 0x03, 0x00, 0x06, 0x00, 0x0E, 0x00, 0x03, 0x06, 0x00, 0xFF, 0x00, 0xFF, 0x00, 0xFF},
       {0x17, 0x0C, 0x00, 0xFE, 0x0A, 0xCD, 0x00, 0x01, 0x00, 0x03, 0x00, 0x0D, 0x00, 0xFF},
       {{0x17}, {0x17, 0x00}, {0x17, 0x0A, 0x00, 0xFE, 0x0A, 0xCD, 0x00, 0x01, 0x00, 0x03, 0x00, 0x0D}}},
      {"ReadFIFOQueue",
       [](MasterBase &m) { return Check(m.ReadFIFOQueue(kUnit, 0x04DE), std::vector<uint16_t>{0x01B8, 0x1284}); },
       {0x18, 0x04, 0xDE},
       {0x18, 0x00, 0x06, 0x00, 0x02, 0x01, 0xB8, 0x12, 0x84},
       {{0x18},
        {0x18, 0x00, 0x06},
        {0x18, 0x00, 0x06, 0x00, 0x03, 0x01, 0xB8, 0x12, 0x84},    // count does not match the byte count
        {0x18, 0x00, 0x04, 0x00, 0x02, 0x01, 0xB8},                // count does not match the data
        {0x18, 0x00, 0x42, 0x00, 0x20, 0x00, 0x00, 0x00, 0x00}}},  // more than a FIFO can hold
      {"ReadDeviceIdentification",
       [](MasterBase &m) {
         DeviceIdentification expected;
         expected.conformity_level = 1;
         expected.objects = {{0, "Company identification"}, {1, "Product code XX"}, {2, "V2.11"}};
         return Check(m.ReadDeviceIdentification(kUnit), expected);
       },
       {0x2B, 0x0E, 0x01, 0x00},
       DeviceIdResponse(1, 0x01, 0x00, 0, {{0, "Company identification"}, {1, "Product code XX"}, {2, "V2.11"}}),
       {{0x2B},
        {0x2B, 0x0E, 0x01, 0x01, 0x00, 0x00},
        {0x2B, 0x0E, 0x01, 0x01, 0x00, 0x00, 0x01, 0x00, 0x03, 'a', 'b'},  // an object cut short
        {0x2B, 0x0E, 0x01, 0x01, 0x00, 0x00, 0x01, 0x00, 0x01, 'a', 'b'},  // a byte too many
        DeviceIdResponse(2, 0x01, 0x00, 0, {{0, "a"}}),                    // answers another question
        DeviceIdResponse(1, 0x01, 0x01, 0, {{0, "a"}}),                    // "more follows" is 0x00 or 0xFF
        DeviceIdResponse(1, 0x01, 0xFF, 0, {{0, "a"}})}},                  // more follows, from where it started
      {"ReadDeviceIdentificationObject",
       [](MasterBase &m) {
         return Check(m.ReadDeviceIdentificationObject(kUnit, core::device_id::kProductCode),
                      std::string("Product code XX"));
       },
       {0x2B, 0x0E, 0x04, 0x01},
       DeviceIdResponse(4, 0x81, 0x00, 0, {{1, "Product code XX"}}),
       {{0x2B},
        {0x2B, 0x0E, 0x04, 0x81, 0x00, 0x00, 0x01, 0x01},
        DeviceIdResponse(4, 0x81, 0x00, 0, {}),              // no object at all
        DeviceIdResponse(4, 0x81, 0x00, 0, {{2, "V2.11"}}),  // not the one asked for
        DeviceIdResponse(1, 0x81, 0x00, 0, {{1, "Product code XX"}})}},
  };
  return operations;
}

template <typename P>
class Master : public ::testing::Test {
 protected:
  static constexpr uint32_t kTimeoutMs = 20;

  Master() { master.SetTimeout(kTimeoutMs); }

  /** @brief Answer the next request with this PDU. */
  void Reply(const Bytes &pdu, uint8_t unit_id = kUnit) {
    transport.replies.push_back(P::Frame(unit_id, next_transaction_id_++, pdu));
  }
  /** @brief Answer the next request with this PDU in a frame that was damaged on the way. */
  void ReplyDamaged(const Bytes &pdu) {
    Bytes frame = P::Frame(kUnit, next_transaction_id_++, pdu);
    if (P::kSerial) {
      frame[frame.size() - 3] ^= 0x01;  // a bit error the checksum catches (for ASCII: a different valid digit)
    } else {
      frame[2] = 0x01;  // TCP has no checksum; a protocol id that is not Modbus
    }
    transport.replies.push_back(frame);
  }
  void NoReply() {
    transport.replies.emplace_back();
    ++next_transaction_id_;
  }
  /** @brief The request the master sent, decoded. */
  auto Sent(size_t index = 0) const {
    return index < transport.written.size() ? P::Unframe(transport.written[index], core::Direction::kRequest)
                                            : typename P::Message{};
  }

  ScriptedTransport transport;
  typename P::Master master{transport};

 private:
  uint16_t next_transaction_id_{1};  // TcpMaster numbers its requests from 1
};

using Protocols = ::testing::Types<Rtu, Ascii, Tcp>;
TYPED_TEST_SUITE(Master, Protocols);

}  // namespace

TYPED_TEST(Master, SendsTheRequestAndReturnsTheResponse) {
  for (const Operation &operation : Operations()) {
    SCOPED_TRACE(operation.name);
    ScriptedTransport transport;
    typename TypeParam::Master master(transport);
    transport.replies.push_back(TypeParam::Frame(kUnit, 1, operation.response));

    const Result<void> result = operation.call(master);
    EXPECT_TRUE(result);
    EXPECT_EQ(result.status(), Status::kOk);
    EXPECT_EQ(result.exception(), ExceptionCode::kNone);

    ASSERT_EQ(transport.written.size(), 1U);
    const auto sent = TypeParam::Unframe(transport.written[0], core::Direction::kRequest);
    ASSERT_TRUE(sent.valid);
    EXPECT_EQ(sent.unit_id, kUnit);
    EXPECT_EQ(sent.pdu, operation.request);
  }
}

TYPED_TEST(Master, ReportsDeviceExceptions) {
  for (const Operation &operation : Operations()) {
    // 5 (acknowledge) included: the device has not done what was asked
    for (ExceptionCode code : {ExceptionCode::kIllegalFunction, ExceptionCode::kIllegalDataAddress,
                               ExceptionCode::kAcknowledge, ExceptionCode::kServerDeviceBusy}) {
      SCOPED_TRACE(operation.name);
      ScriptedTransport transport;
      typename TypeParam::Master master(transport);
      const Bytes exception{static_cast<uint8_t>(operation.request[0] | 0x80), static_cast<uint8_t>(code)};
      transport.replies.push_back(TypeParam::Frame(kUnit, 1, exception));

      const Result<void> result = operation.call(master);
      EXPECT_FALSE(result);
      EXPECT_EQ(result.status(), Status::kException);
      EXPECT_EQ(result.exception(), code);
    }
  }
}

TYPED_TEST(Master, TimesOutWithoutAResponse) {
  for (const Operation &operation : Operations()) {
    SCOPED_TRACE(operation.name);
    ScriptedTransport transport;
    typename TypeParam::Master master(transport);
    master.SetTimeout(5);
    EXPECT_EQ(operation.call(master).status(), Status::kTimeout);
    EXPECT_EQ(transport.written.size(), 1U);
  }
}

TYPED_TEST(Master, AResponseThatIsAlreadyThereCountsWhenTheTimeIsUp) {
  // The time runs out while the request is being written: on a loaded machine, or on a slow serial line whose
  // Flush() waits until the last bit is out. What has arrived by then is still the answer.
  class SlowToWrite final : public ScriptedTransport {
   public:
    int Write(core::ByteView data) override {
      std::this_thread::sleep_for(std::chrono::milliseconds(30));
      return ScriptedTransport::Write(data);
    }
  };
  for (const size_t chunk : {std::numeric_limits<size_t>::max(), size_t{1}}) {
    SlowToWrite transport;
    transport.chunk = chunk;  // all at once, and a byte at a time
    typename TypeParam::Master master(transport);
    master.SetTimeout(5);
    transport.replies.push_back(TypeParam::Frame(kUnit, 1, {0x03, 0x04, 0x12, 0x34, 0x56, 0x78}));
    const auto registers = master.ReadHoldingRegisters(kUnit, 0, 2);
    ASSERT_TRUE(registers) << static_cast<int>(registers.status());
    EXPECT_EQ(*registers, (std::vector<uint16_t>{0x1234, 0x5678}));

    // Half a response is not one, and is not waited for either
    Bytes half = TypeParam::Frame(kUnit, 2, {0x03, 0x04, 0x12, 0x34, 0x56, 0x78});
    half.resize(half.size() / 2);
    transport.replies.push_back(half);
    const auto start = std::chrono::steady_clock::now();
    EXPECT_EQ(master.ReadHoldingRegisters(kUnit, 0, 2).status(), Status::kTimeout);
    EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::milliseconds(30 + 25));
  }
}

TYPED_TEST(Master, RejectsResponsesThatDoNotAnswerTheRequest) {
  for (const Operation &operation : Operations()) {
    for (const Bytes &response : operation.malformed) {
      SCOPED_TRACE(operation.name + " " + ::testing::PrintToString(response));
      ScriptedTransport transport;
      typename TypeParam::Master master(transport);
      master.SetTimeout(5);
      transport.replies.push_back(TypeParam::Frame(kUnit, 1, response));

      const Result<void> result = operation.call(master);
      EXPECT_FALSE(result);
      const Status status = result.status();
      if (std::is_same_v<TypeParam, Rtu>) {
        // RTU frames have no length field: a response shorter than its function code implies never completes
        EXPECT_TRUE(status == Status::kMalformedResponse || status == Status::kTimeout) << static_cast<int>(status);
      } else {
        EXPECT_EQ(status, Status::kMalformedResponse);
      }
    }
  }
}

TYPED_TEST(Master, RefusesArgumentsTheProtocolCannotExpress) {
  auto &m = this->master;
  const std::vector<uint16_t> registers(200);
  const std::array<bool, 2000> coils{};
  const std::vector<std::tuple<uint16_t, uint16_t, uint16_t>> no_reads;
  const std::vector<std::tuple<uint16_t, uint16_t, std::vector<uint16_t>>> no_writes;
  const std::vector<std::tuple<uint16_t, uint16_t, uint16_t>> long_read{{1, 0, 126}};
  const std::vector<std::tuple<uint16_t, uint16_t, std::vector<uint16_t>>> long_write{{1, 0, registers}};
  const std::vector<std::function<Result<void>()>> calls{
      [&] { return m.ReadHoldingRegisters(kUnit, 0, 0); },
      [&] { return m.ReadHoldingRegisters(kUnit, 0, 126); },
      [&] { return m.ReadHoldingRegisters(kUnit, 0xFFFF, 2); },
      [&] { return m.ReadInputRegisters(kUnit, 0, 126); },
      [&] { return m.ReadCoils(kUnit, 0, 0); },
      [&] { return m.ReadCoils(kUnit, 0, 2001); },
      [&] { return m.ReadDiscreteInputs(kUnit, 0, 2001); },
      [&] { return m.WriteMultipleRegisters(kUnit, 0, supermb::core::Span<const uint16_t>()); },
      [&] { return m.WriteMultipleRegisters(kUnit, 0, supermb::core::Span<const uint16_t>(registers).First(124)); },
      [&] { return m.WriteMultipleCoils(kUnit, 0, supermb::core::Span<const bool>()); },
      [&] { return m.WriteMultipleCoils(kUnit, 0, supermb::core::Span<const bool>(coils).First(1969)); },
      [&] {
        return m.ReadWriteMultipleRegisters(kUnit, 0, 126, 0, supermb::core::Span<const uint16_t>(registers).First(1));
      },
      [&] {
        return m.ReadWriteMultipleRegisters(kUnit, 0, 1, 0, supermb::core::Span<const uint16_t>(registers).First(122));
      },
      [&] { return m.ReadFileRecord(kUnit, no_reads); },
      [&] { return m.ReadFileRecord(kUnit, long_read); },
      [&] { return m.WriteFileRecord(kUnit, no_writes); },
      [&] { return m.WriteFileRecord(kUnit, long_write); },
      [&] { return m.Diagnostics(kUnit, 0, Bytes(300)); },
  };
  for (size_t i = 0; i < calls.size(); ++i) {
    SCOPED_TRACE(i);
    EXPECT_EQ(calls[i]().status(), Status::kInvalidArgument);
  }
  EXPECT_TRUE(this->transport.written.empty());
}

TYPED_TEST(Master, AcceptsTheLargestRequests) {
  const std::vector<uint16_t> registers(123, 0xBEEF);
  const std::array<bool, 1968> coils{};
  this->Reply({0x10, 0x00, 0x00, 0x00, 0x7B});
  EXPECT_TRUE(this->master.WriteMultipleRegisters(kUnit, 0, registers));
  this->Reply({0x0F, 0x00, 0x00, 0x07, 0xB0});
  EXPECT_TRUE(this->master.WriteMultipleCoils(kUnit, 0, coils));
  this->Reply(supermb::test::Padded({0x03, 250}, 252, 0x11));
  EXPECT_EQ(this->master.ReadHoldingRegisters(kUnit, 0xFF83, 125), std::vector<uint16_t>(125, 0x1111));
  EXPECT_EQ(this->Sent(0).pdu.size(), 252U);
}

TYPED_TEST(Master, TransportFailuresAreReported) {
  this->transport.fail_write = true;
  EXPECT_EQ(this->master.WriteSingleRegister(kUnit, 0, 1).status(), Status::kTransportError);

  this->transport.fail_write = false;
  this->transport.fail_flush = true;
  EXPECT_EQ(this->master.ReadHoldingRegisters(kUnit, 0, 1).status(), Status::kTransportError);
}

TYPED_TEST(Master, SkipsResponsesToSomethingElse) {
  // A response is known by its unit id on a serial line, where other devices' answers pass by, and by its
  // transaction id over TCP
  const Bytes other = TypeParam::kSerial ? TypeParam::Frame(2, 0, {0x03, 0x02, 0xBA, 0xD0})
                                         : TypeParam::Frame(kUnit, 0x7777, {0x03, 0x02, 0xBA, 0xD0});
  Bytes stream = other;
  const Bytes own = TypeParam::Frame(kUnit, 1, {0x03, 0x02, 0x12, 0x34});
  stream.insert(stream.end(), own.begin(), own.end());
  this->transport.replies.push_back(stream);
  EXPECT_EQ(this->master.ReadHoldingRegisters(kUnit, 0, 1), std::vector<uint16_t>{0x1234});

  this->transport.replies.push_back(other);
  EXPECT_EQ(this->master.ReadHoldingRegisters(kUnit, 0, 1).status(), Status::kTimeout);
}

TEST(MasterTcp, TheRightTransactionFromAnotherUnitIsMalformed) {
  // The transaction id says this is the answer, so there is nothing better to wait for
  ScriptedTransport transport;
  TcpMaster master(transport);
  master.SetTimeout(20);
  transport.replies.push_back(Tcp::Frame(2, 1, {0x03, 0x02, 0xBA, 0xD0}));
  EXPECT_EQ(master.ReadHoldingRegisters(kUnit, 0, 1).status(), Status::kMalformedResponse);
}

TYPED_TEST(Master, SurvivesResponsesArrivingByteByByte) {
  this->transport.chunk = 1;
  for (const Operation &operation : Operations()) {
    SCOPED_TRACE(operation.name);
    this->Reply(operation.response);
    EXPECT_TRUE(operation.call(this->master));
  }
}

TYPED_TEST(Master, RetriesLostResponsesOnly) {
  auto &m = this->master;
  EXPECT_EQ(m.GetRetries(), 0U);
  m.SetRetries(2);

  this->NoReply();
  this->NoReply();
  this->Reply({0x03, 0x02, 0x12, 0x34});
  EXPECT_EQ(m.ReadHoldingRegisters(kUnit, 0, 1), std::vector<uint16_t>{0x1234});
  EXPECT_EQ(this->transport.written.size(), 3U);
  EXPECT_EQ(this->Sent(2).pdu, this->Sent(0).pdu);

  // Three attempts, all lost
  this->NoReply();
  this->NoReply();
  this->NoReply();
  EXPECT_EQ(m.ReadHoldingRegisters(kUnit, 0, 1).status(), Status::kTimeout);
  EXPECT_EQ(this->transport.written.size(), 6U);

  // An exception is an answer: asking again would not change it
  this->Reply({0x83, 0x02});
  EXPECT_EQ(m.ReadHoldingRegisters(kUnit, 0, 1).status(), Status::kException);
  EXPECT_EQ(this->transport.written.size(), 7U);
}

TYPED_TEST(Master, WaitsAsLongAsConfigured) {
  using Clock = std::chrono::steady_clock;
  auto &m = this->master;
  EXPECT_EQ(typename TypeParam::Master(this->transport).GetTimeout(), 1000U);
  m.SetTimeout(60);
  EXPECT_EQ(m.GetTimeout(), 60U);
  const auto start = Clock::now();
  EXPECT_FALSE(m.ReadHoldingRegisters(kUnit, 0, 1).has_value());
  const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count();
  EXPECT_GE(elapsed, 59);  // the library reads the clock in whole milliseconds
  EXPECT_LT(elapsed, 1000);
}

TYPED_TEST(Master, BroadcastsOnSerialLinesOnly) {
  if (TypeParam::kSerial) {
    // Nobody answers a broadcast, so there is nothing to wait for
    EXPECT_TRUE(this->master.WriteSingleRegister(0, 1, 3));
    EXPECT_EQ(this->master.WriteMultipleCoils(0, 1, std::array<bool, 2>{true, true}).status(), Status::kOk);
    EXPECT_EQ(this->Sent(0).unit_id, 0);
    EXPECT_EQ(this->Sent(0).pdu, (Bytes{0x06, 0x00, 0x01, 0x00, 0x03}));
    EXPECT_EQ(this->Sent(1).unit_id, 0);
    EXPECT_EQ(this->Sent(1).pdu, (Bytes{0x0F, 0x00, 0x01, 0x00, 0x02, 0x01, 0x03}));
    // Reads cannot be broadcast, so an answer is expected and none comes
    EXPECT_EQ(this->master.ReadHoldingRegisters(0, 1, 1).status(), Status::kTimeout);

    // The same with a request the caller built: it succeeds, and there is no response to return
    const Bytes pdu{0x06, 0x00, 0x01, 0x00, 0x03};
    const auto sent = this->master.Execute(core::Request::Pdu(0, pdu));
    ASSERT_TRUE(sent.has_value());
    EXPECT_EQ(sent.status(), Status::kOk);
    EXPECT_TRUE(sent->empty());

    // Every write that changes nothing but the addressed data can be broadcast
    EXPECT_TRUE(this->master.WriteMultipleRegisters(0, 0, std::array<uint16_t, 3>{100, 200, 300}));
    EXPECT_EQ(this->Sent(4).unit_id, 0);
    EXPECT_EQ(this->Sent(4).pdu, (Bytes{0x10, 0x00, 0x00, 0x00, 0x03, 0x06, 0x00, 0x64, 0x00, 0xC8, 0x01, 0x2C}));
    EXPECT_TRUE(this->master.WriteSingleCoil(0, 0, true));
    EXPECT_EQ(this->Sent(5).unit_id, 0);
    EXPECT_EQ(this->Sent(5).pdu, (Bytes{0x05, 0x00, 0x00, 0xFF, 0x00}));
    EXPECT_TRUE(this->master.WriteMultipleCoils(0, 0, std::array<bool, 4>{true, false, true, false}));
    EXPECT_EQ(this->Sent(6).unit_id, 0);
    EXPECT_EQ(this->Sent(6).pdu, (Bytes{0x0F, 0x00, 0x00, 0x00, 0x04, 0x01, 0x05}));
    const std::vector<std::tuple<uint16_t, uint16_t, std::vector<uint16_t>>> records{{4, 7, {0x06AF, 0x04BE}}};
    EXPECT_TRUE(this->master.WriteFileRecord(0, records));
    EXPECT_EQ(this->Sent(7).unit_id, 0);
    EXPECT_EQ(this->Sent(7).pdu, (Bytes{0x15, 0x0B, 0x06, 0x00, 0x04, 0x00, 0x07, 0x00, 0x02, 0x06, 0xAF, 0x04, 0xBE}));
    EXPECT_EQ(this->transport.written.size(), 8U);
  } else {
    // Over TCP, unit 0 is the device at the other end, and it answers
    this->Reply({0x06, 0x00, 0x01, 0x00, 0x03}, 0);
    EXPECT_TRUE(this->master.WriteSingleRegister(0, 1, 3));
    EXPECT_EQ(this->master.WriteSingleRegister(0, 1, 3).status(), Status::kTimeout);
  }
}

TYPED_TEST(Master, LittleEndianRegisters) {
  WireFormatOptions options;
  options.byte_order = ByteOrder::LittleEndian;
  typename TypeParam::Master master(this->transport, options);
  this->Reply({0x03, 0x04, 0x34, 0x12, 0x78, 0x56});
  EXPECT_EQ(master.ReadHoldingRegisters(kUnit, 0x0102, 2), (std::vector<uint16_t>{0x1234, 0x5678}));
  EXPECT_EQ(this->Sent().pdu, (Bytes{0x03, 0x02, 0x01, 0x02, 0x00}));
}

// ---------------------------------------------------------------------------------------------------------------------
// 32-bit floats in pairs of holding registers
// ---------------------------------------------------------------------------------------------------------------------

TYPED_TEST(Master, ReadsAndWritesFloats) {
  auto &m = this->master;
  // 1.0f = 0x3F800000, -2.5f = 0xC0200000
  this->Reply({0x03, 0x08, 0x3F, 0x80, 0x00, 0x00, 0xC0, 0x20, 0x00, 0x00});
  EXPECT_EQ(m.ReadFloats(kUnit, 10, 2), (std::vector<float>{1.0F, -2.5F}));
  EXPECT_EQ(this->Sent(0).pdu, (Bytes{0x03, 0x00, 0x0A, 0x00, 0x04}));

  this->Reply({0x10, 0x00, 0x0A, 0x00, 0x04});
  EXPECT_TRUE(m.WriteFloats(kUnit, 10, std::array<float, 2>{1.0F, -2.5F}));
  EXPECT_EQ(this->Sent(1).pdu,
            (Bytes{0x10, 0x00, 0x0A, 0x00, 0x04, 0x08, 0x3F, 0x80, 0x00, 0x00, 0xC0, 0x20, 0x00, 0x00}));

  // Nothing to write is not an error, and nothing is sent
  EXPECT_TRUE(m.WriteFloats(kUnit, 10, supermb::core::Span<const float>()));
  EXPECT_EQ(this->transport.written.size(), 2U);

  EXPECT_EQ(m.ReadFloats(kUnit, 10, 0).status(), Status::kInvalidArgument);
  EXPECT_EQ(m.ReadFloats(kUnit, 10, 63).status(), Status::kInvalidArgument);  // 126 registers

  this->NoReply();
  EXPECT_EQ(m.ReadFloats(kUnit, 10, 1).status(), Status::kTimeout);
  this->Reply({0x83, 0x02});
  const auto refused = m.ReadFloats(kUnit, 10, 1);
  EXPECT_FALSE(refused.has_value());
  EXPECT_EQ(refused.status(), Status::kException);
  EXPECT_EQ(refused.exception(), ExceptionCode::kIllegalDataAddress);
}

TYPED_TEST(Master, FloatWordAndByteOrder) {
  WireFormatOptions options;
  options.word_order = WordOrder::LowWordFirst;
  typename TypeParam::Master low_word_first(this->transport, options);
  this->Reply({0x03, 0x04, 0x00, 0x00, 0x3F, 0x80});
  EXPECT_EQ(low_word_first.ReadFloats(kUnit, 0, 1), std::vector<float>{1.0F});

  options.byte_order = ByteOrder::LittleEndian;
  typename TypeParam::Master little_endian(this->transport, options);
  // The second request of this test, so over TCP its transaction id is 1 again for the new master
  this->transport.replies.push_back(TypeParam::Frame(kUnit, 1, {0x03, 0x04, 0x00, 0x00, 0x80, 0x3F}));
  EXPECT_EQ(little_endian.ReadFloats(kUnit, 0, 1), std::vector<float>{1.0F});
}

TYPED_TEST(Master, FloatCountCanMeanRegisters) {
  WireFormatOptions options;
  options.float_count_semantics = FloatCountSemantics::CountIsRegisterCount;
  typename TypeParam::Master master(this->transport, options);
  master.SetTimeout(this->kTimeoutMs);
  this->Reply({0x03, 0x08, 0x3F, 0x80, 0x00, 0x00, 0xC0, 0x20, 0x00, 0x00});
  EXPECT_EQ(master.ReadFloats(kUnit, 10, 4), (std::vector<float>{1.0F, -2.5F}));
  EXPECT_EQ(this->Sent(0).pdu, (Bytes{0x03, 0x00, 0x0A, 0x00, 0x04}));

  EXPECT_EQ(master.ReadFloats(kUnit, 10, 1).status(), Status::kInvalidArgument);  // half a float
}

TYPED_TEST(Master, FloatRangeIsEnforcedBeforeSending) {
  WireFormatOptions options;
  options.float_range = FloatRange{100, 4};  // registers 100 to 103
  typename TypeParam::Master master(this->transport, options);
  master.SetTimeout(this->kTimeoutMs);
  const std::array<float, 2> two{1.0F, 2.0F};
  const std::array<float, 3> three{1.0F, 2.0F, 3.0F};

  EXPECT_FALSE(master.ReadFloats(kUnit, 98, 1).has_value());   // starts before
  EXPECT_FALSE(master.ReadFloats(kUnit, 102, 2).has_value());  // runs past the end
  EXPECT_FALSE(master.ReadFloats(kUnit, 104, 1).has_value());  // starts after
  EXPECT_FALSE(master.WriteFloats(kUnit, 98, two));
  EXPECT_EQ(master.WriteFloats(kUnit, 100, three).status(), Status::kInvalidArgument);
  EXPECT_TRUE(this->transport.written.empty());

  this->Reply({0x10, 0x00, 0x64, 0x00, 0x04});
  EXPECT_TRUE(master.WriteFloats(kUnit, 100, two));
  this->Reply({0x03, 0x04, 0x40, 0x00, 0x00, 0x00});
  EXPECT_EQ(master.ReadFloats(kUnit, 102, 1), std::vector<float>{2.0F});
}

TYPED_TEST(Master, DamagedResponsesAreNotAccepted) {
  this->ReplyDamaged({0x03, 0x02, 0x12, 0x34});
  const auto damaged = this->master.ReadHoldingRegisters(kUnit, 0, 1);
  EXPECT_FALSE(damaged.has_value());
  // On a serial line the frame is dropped and nothing else arrives; a TCP stream that is not Modbus has failed
  EXPECT_EQ(damaged.status(), TypeParam::kSerial ? Status::kTimeout : Status::kFramingError);

  // The damage does not outlast the exchange
  this->Reply({0x03, 0x02, 0x12, 0x34});
  EXPECT_EQ(this->master.ReadHoldingRegisters(kUnit, 0, 1), std::vector<uint16_t>{0x1234});
}

TYPED_TEST(Master, CoilCountsThatFillWholeBytes) {
  this->Reply({0x01, 0x01, 0xAA});
  EXPECT_EQ(this->master.ReadCoils(kUnit, 0, 8),
            (std::vector<bool>{false, true, false, true, false, true, false, true}));
  EXPECT_EQ(this->Sent(0).pdu, (Bytes{0x01, 0x00, 0x00, 0x00, 0x08}));

  this->Reply({0x0F, 0x00, 0x00, 0x00, 0x08});
  EXPECT_TRUE(this->master.WriteMultipleCoils(kUnit, 0,
                                              std::array<bool, 8>{true, false, true, false, true, false, true, false}));
  EXPECT_EQ(this->Sent(1).pdu, (Bytes{0x0F, 0x00, 0x00, 0x00, 0x08, 0x01, 0x55}));
}

TYPED_TEST(Master, WritesACoilOff) {
  this->Reply({0x05, 0x00, 0x0A, 0x00, 0x00});
  EXPECT_TRUE(this->master.WriteSingleCoil(kUnit, 10, false));
  EXPECT_EQ(this->Sent(0).pdu, (Bytes{0x05, 0x00, 0x0A, 0x00, 0x00}));
}

TYPED_TEST(Master, FileRecordRequestsUpToTheLargestPdu) {
  // Reading: 35 records fit in a request (byte count 245), 36 do not
  std::vector<std::tuple<uint16_t, uint16_t, uint16_t>> reads;
  Bytes response{0x14, 140};
  for (uint16_t record = 0; record < 35; ++record) {
    reads.emplace_back(uint16_t{1}, record, uint16_t{1});
    response.insert(response.end(), {0x03, 0x06, 0x00, static_cast<uint8_t>(record)});
  }
  this->Reply(response);
  const auto records = this->master.ReadFileRecord(kUnit, reads);
  ASSERT_TRUE(records.has_value());
  EXPECT_EQ(records->size(), 35U);
  EXPECT_EQ(records->at({1, 34}), std::vector<uint16_t>{34});
  EXPECT_EQ(this->Sent(0).pdu.size(), 247U);
  EXPECT_EQ(this->Sent(0).pdu[1], 245);

  reads.emplace_back(uint16_t{1}, uint16_t{35}, uint16_t{1});
  EXPECT_EQ(this->master.ReadFileRecord(kUnit, reads).status(), Status::kInvalidArgument);

  // Writing: a record of 122 registers makes a PDU of 253 bytes, the largest there is; 123 do not fit
  const Bytes request = supermb::test::Padded({0x15, 251, 0x06, 0x00, 0x04, 0x00, 0x07, 0x00, 122}, 253, 0x00);
  this->Reply(request);
  const std::vector<std::tuple<uint16_t, uint16_t, std::vector<uint16_t>>> fits{{4, 7, std::vector<uint16_t>(122)}};
  EXPECT_TRUE(this->master.WriteFileRecord(kUnit, fits));
  EXPECT_EQ(this->Sent(1).pdu, request);

  const std::vector<std::tuple<uint16_t, uint16_t, std::vector<uint16_t>>> too_long{{4, 7, std::vector<uint16_t>(123)}};
  EXPECT_EQ(this->master.WriteFileRecord(kUnit, too_long).status(), Status::kInvalidArgument);
  EXPECT_EQ(this->transport.written.size(), 2U);
}

// ---------------------------------------------------------------------------------------------------------------------
// Execute(): requests the caller builds
// ---------------------------------------------------------------------------------------------------------------------

TYPED_TEST(Master, ReadsADeviceIdentificationThatTakesSeveralResponses) {
  auto &m = this->master;
  this->Reply(DeviceIdResponse(3, 0x83, 0xFF, 2, {{0, "Acme"}, {1, "X1"}}));
  this->Reply(DeviceIdResponse(3, 0x83, 0xFF, 0x80, {{2, "1.0"}, {4, "Pump"}}));
  this->Reply(DeviceIdResponse(3, 0x83, 0x00, 0, {{0x80, "own"}, {0xFF, ""}}));
  const auto id = m.ReadDeviceIdentification(kUnit, core::DeviceIdCode::kExtended);
  ASSERT_TRUE(id.has_value());
  EXPECT_EQ(id->conformity_level, 3);
  EXPECT_TRUE(id->individual_access);
  EXPECT_EQ(id->objects, (std::map<uint8_t, std::string>{
                             {0, "Acme"}, {1, "X1"}, {2, "1.0"}, {4, "Pump"}, {0x80, "own"}, {0xFF, ""}}));
  EXPECT_EQ(id->Get(core::device_id::kVendorName), "Acme");
  EXPECT_EQ(id->Get(core::device_id::kProductName), "Pump");
  EXPECT_EQ(id->Get(core::device_id::kModelName), "");
  // Each request goes on where the response before it said
  ASSERT_EQ(this->transport.written.size(), 3U);
  EXPECT_EQ(this->Sent(0).pdu, (Bytes{0x2B, 0x0E, 0x03, 0x00}));
  EXPECT_EQ(this->Sent(1).pdu, (Bytes{0x2B, 0x0E, 0x03, 0x02}));
  EXPECT_EQ(this->Sent(2).pdu, (Bytes{0x2B, 0x0E, 0x03, 0x80}));
}

TYPED_TEST(Master, ADeviceIdentificationThatFailsHalfwayFails) {
  auto &m = this->master;
  this->Reply(DeviceIdResponse(1, 0x81, 0xFF, 1, {{0, "Acme"}}));
  this->Reply({0xAB, 0x04});
  auto id = m.ReadDeviceIdentification(kUnit);
  EXPECT_FALSE(id.has_value());
  EXPECT_EQ(id.status(), Status::kException);
  EXPECT_EQ(id.exception(), ExceptionCode::kServerDeviceFailure);
}

TYPED_TEST(Master, ADeviceIdentificationThatGoesInCirclesEnds) {
  // A device that keeps saying "more follows" without getting anywhere must not keep the caller for ever
  auto &m = this->master;
  this->Reply(DeviceIdResponse(1, 0x81, 0xFF, 1, {{0, "Acme"}}));
  this->Reply(DeviceIdResponse(1, 0x81, 0xFF, 1, {{1, "X1"}}));
  EXPECT_EQ(m.ReadDeviceIdentification(kUnit).status(), Status::kMalformedResponse);
  EXPECT_EQ(this->transport.written.size(), 2U);
}

TYPED_TEST(Master, DeviceIdentificationArguments) {
  auto &m = this->master;
  // One object is asked for with ReadDeviceIdentificationObject()
  EXPECT_EQ(m.ReadDeviceIdentification(kUnit, core::DeviceIdCode::kIndividual).status(), Status::kInvalidArgument);
  EXPECT_EQ(m.ReadDeviceIdentification(kUnit, static_cast<core::DeviceIdCode>(9)).status(), Status::kInvalidArgument);
  EXPECT_TRUE(this->transport.written.empty());

  this->Reply({0xAB, 0x02});
  const auto object = m.ReadDeviceIdentificationObject(kUnit, 0x90);
  EXPECT_EQ(object.status(), Status::kException);
  EXPECT_EQ(object.exception(), ExceptionCode::kIllegalDataAddress);
  EXPECT_EQ(this->Sent(0).pdu, (Bytes{0x2B, 0x0E, 0x04, 0x90}));
}

TYPED_TEST(Master, ExecuteReturnsResponsesAndExceptions) {
  auto &m = this->master;
  const Bytes pdu{0x03, 0x00, 0x6B, 0x00, 0x03};
  const core::Request request = core::Request::Pdu(kUnit, pdu);

  this->Reply({0x03, 0x06, 0x02, 0x2B, 0x00, 0x00, 0x00, 0x64});
  auto response = m.Execute(request);
  ASSERT_TRUE(response.has_value());
  EXPECT_EQ(response.status(), Status::kOk);
  EXPECT_EQ(response.exception(), ExceptionCode::kNone);
  EXPECT_EQ(*response, (Bytes{0x03, 0x06, 0x02, 0x2B, 0x00, 0x00, 0x00, 0x64}));
  EXPECT_EQ(this->Sent(0).pdu, pdu);

  this->Reply({0x83, 0x05});
  response = m.Execute(request);
  EXPECT_FALSE(response.has_value());
  EXPECT_EQ(response.status(), Status::kException);
  EXPECT_EQ(response.exception(), ExceptionCode::kAcknowledge);

  m.SetTimeout(5);
  EXPECT_EQ(m.Execute(request).status(), Status::kTimeout);

  this->transport.fail_write = true;
  EXPECT_EQ(m.Execute(request).status(), Status::kTransportError);
}

TYPED_TEST(Master, ExecuteHandlesUnknownFunctionCodes) {
  const Bytes pdu{0x41, 0x01, 0x02};
  this->Reply({0x41, 0x09, 0x08, 0x07});
  const auto response = this->master.Execute(core::Request::Pdu(kUnit, pdu));
  ASSERT_TRUE(response.has_value());
  EXPECT_EQ(*response, (Bytes{0x41, 0x09, 0x08, 0x07}));
  EXPECT_EQ(this->Sent(0).pdu, pdu);
}

TYPED_TEST(Master, ExecuteChecksTheResponseAsAsked) {
  // A request built from bytes is only checked for its function code unless it says what to expect
  const Bytes pdu{0x03, 0x00, 0x00, 0x00, 0x02};
  this->Reply({0x03, 0x02, 0x00, 0x01});  // one register where two were asked for
  EXPECT_EQ(this->master.Execute(core::Request::Pdu(kUnit, pdu)), (Bytes{0x03, 0x02, 0x00, 0x01}));
  // A typed request is validated like the typed call, and returns the whole response PDU
  this->Reply({0x03, 0x04, 0x00, 0x01, 0x00, 0x02});
  EXPECT_EQ(this->master.Execute(core::Request::ReadHoldingRegisters(kUnit, 0, 2)),
            (Bytes{0x03, 0x04, 0x00, 0x01, 0x00, 0x02}));
  this->Reply({0x03, 0x02, 0x00, 0x01});
  EXPECT_EQ(this->master.Execute(core::Request::ReadHoldingRegisters(kUnit, 0, 2)).status(),
            Status::kMalformedResponse);
}

TEST(MasterTcp, NumbersItsTransactions) {
  ScriptedTransport transport;
  TcpMaster master(transport);
  master.SetTimeout(5);
  (void)master.ReadExceptionStatus(kUnit);
  (void)master.ReadExceptionStatus(kUnit);
  EXPECT_EQ(Tcp::Unframe(transport.written[0], core::Direction::kRequest).transaction_id, 1);
  EXPECT_EQ(Tcp::Unframe(transport.written[1], core::Direction::kRequest).transaction_id, 2);

  // A late answer to the request that timed out must not be taken for the answer to the next one
  Bytes stream = Tcp::Frame(kUnit, 2, {0x07, 0xBA});
  const Bytes current = Tcp::Frame(kUnit, 3, {0x07, 0x6D});
  stream.insert(stream.end(), current.begin(), current.end());
  transport.Receive(stream);
  EXPECT_EQ(master.ReadExceptionStatus(kUnit), uint8_t{0x6D});
}
