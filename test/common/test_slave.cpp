// Every request a slave can receive, over every protocol: what it answers, what it changes, and what it ignores.
#include <cstdint>
#include <functional>
#include <gtest/gtest.h>
#include <map>
#include <string>
#include <vector>
#include "../support/padded.hpp"
#include "../support/test_support.hpp"

using namespace supermb;        // NOLINT(google-build-using-namespace)
using namespace supermb::test;  // NOLINT(google-build-using-namespace)

namespace {

constexpr uint8_t kUnit = 1;
constexpr uint16_t kTransaction = 0x1234;

/**
 * @brief Give a slave the data the cases below expect.
 *
 * Holding registers 0-19 hold 0x0100 + address, input registers 0-9 hold 0x0200 + address, every third coil of 0-31
 * is on, and the odd discrete inputs of 0-15 are on.
 */
template <typename SlaveT>
void Populate(SlaveT &slave) {
  slave.AddHoldingRegisters({0, 20});
  slave.AddInputRegisters({0, 10});
  slave.AddCoils({0, 32});
  slave.AddDiscreteInputs({0, 16});
  for (uint16_t i = 0; i < 20; ++i) {
    slave.SetHoldingRegister(i, static_cast<uint16_t>(0x0100 + i));
  }
  for (uint16_t i = 0; i < 10; ++i) {
    slave.SetInputRegister(i, static_cast<uint16_t>(0x0200 + i));
  }
  for (uint16_t i = 0; i < 32; ++i) {
    slave.SetCoil(i, i % 3 == 0);
  }
  for (uint16_t i = 0; i < 16; ++i) {
    slave.SetDiscreteInput(i, i % 2 == 1);
  }
  slave.SetFIFOQueue(0x04DE, {0x01B8, 0x1284});
  slave.SetFIFOQueue(0x0500, std::vector<uint16_t>(32, 7));  // one more than a response can carry
  slave.SetFIFOQueue(0x0600, {});
}

struct Case {
  std::string name;
  Bytes request;
  Bytes response;
};

// What a populated slave answers. Each case runs against a fresh slave.
const std::vector<Case> &Cases() {
  static const std::vector<Case> cases{
      // 01 Read Coils
      {"ReadCoils", {0x01, 0x00, 0x00, 0x00, 0x0A}, {0x01, 0x02, 0x49, 0x02}},
      {"ReadCoils exactly one byte", {0x01, 0x00, 0x08, 0x00, 0x08}, {0x01, 0x01, 0x92}},
      {"ReadCoils one", {0x01, 0x00, 0x00, 0x00, 0x01}, {0x01, 0x01, 0x01}},
      {"ReadCoils nine", {0x01, 0x00, 0x00, 0x00, 0x09}, {0x01, 0x02, 0x49, 0x00}},
      {"ReadCoils past the end", {0x01, 0x00, 0x1E, 0x00, 0x05}, {0x81, 0x02}},
      {"ReadCoils unmapped", {0x01, 0x01, 0x00, 0x00, 0x01}, {0x81, 0x02}},
      {"ReadCoils none", {0x01, 0x00, 0x00, 0x00, 0x00}, {0x81, 0x03}},
      {"ReadCoils too many", {0x01, 0x00, 0x00, 0x07, 0xD1}, {0x81, 0x03}},
      {"ReadCoils short request", {0x01, 0x00, 0x00, 0x00}, {0x81, 0x03}},
      // 02 Read Discrete Inputs
      {"ReadDiscreteInputs", {0x02, 0x00, 0x00, 0x00, 0x10}, {0x02, 0x02, 0xAA, 0xAA}},
      {"ReadDiscreteInputs past the end", {0x02, 0x00, 0x0F, 0x00, 0x02}, {0x82, 0x02}},
      {"ReadDiscreteInputs too many", {0x02, 0x00, 0x00, 0x07, 0xD1}, {0x82, 0x03}},
      // 03 Read Holding Registers
      {"ReadHoldingRegisters", {0x03, 0x00, 0x02, 0x00, 0x03}, {0x03, 0x06, 0x01, 0x02, 0x01, 0x03, 0x01, 0x04}},
      {"ReadHoldingRegisters past the end", {0x03, 0x00, 0x12, 0x00, 0x04}, {0x83, 0x02}},
      {"ReadHoldingRegisters unmapped", {0x03, 0x00, 0x64, 0x00, 0x01}, {0x83, 0x02}},
      {"ReadHoldingRegisters past address 65535", {0x03, 0xFF, 0xFF, 0x00, 0x02}, {0x83, 0x02}},
      {"ReadHoldingRegisters none", {0x03, 0x00, 0x00, 0x00, 0x00}, {0x83, 0x03}},
      {"ReadHoldingRegisters too many", {0x03, 0x00, 0x00, 0x00, 0x7E}, {0x83, 0x03}},
      {"ReadHoldingRegisters short request", {0x03, 0x00, 0x00}, {0x83, 0x03}},
      {"ReadHoldingRegisters no data at all", {0x03}, {0x83, 0x03}},
      // 04 Read Input Registers
      {"ReadInputRegisters", {0x04, 0x00, 0x00, 0x00, 0x02}, {0x04, 0x04, 0x02, 0x00, 0x02, 0x01}},
      {"ReadInputRegisters past the end", {0x04, 0x00, 0x09, 0x00, 0x02}, {0x84, 0x02}},
      {"ReadInputRegisters too many", {0x04, 0x00, 0x00, 0x00, 0x7E}, {0x84, 0x03}},
      // 05 Write Single Coil
      {"WriteSingleCoil on", {0x05, 0x00, 0x04, 0xFF, 0x00}, {0x05, 0x00, 0x04, 0xFF, 0x00}},
      {"WriteSingleCoil off", {0x05, 0x00, 0x03, 0x00, 0x00}, {0x05, 0x00, 0x03, 0x00, 0x00}},
      {"WriteSingleCoil neither on nor off", {0x05, 0x00, 0x03, 0x12, 0x34}, {0x85, 0x03}},
      {"WriteSingleCoil unmapped", {0x05, 0x00, 0x40, 0xFF, 0x00}, {0x85, 0x02}},
      {"WriteSingleCoil short request", {0x05, 0x00, 0x03}, {0x85, 0x03}},
      // 06 Write Single Register
      {"WriteSingleRegister", {0x06, 0x00, 0x05, 0xAB, 0xCD}, {0x06, 0x00, 0x05, 0xAB, 0xCD}},
      {"WriteSingleRegister unmapped", {0x06, 0x00, 0x64, 0x00, 0x01}, {0x86, 0x02}},
      {"WriteSingleRegister short request", {0x06, 0x00, 0x05, 0xAB}, {0x86, 0x03}},
      // 07 Read Exception Status, 08 Diagnostics
      {"ReadExceptionStatus", {0x07}, {0x07, 0x00}},
      {"Diagnostics return query data", {0x08, 0x00, 0x00, 0xA5, 0x37}, {0x08, 0x00, 0x00, 0xA5, 0x37}},
      {"Diagnostics odd amount of data", {0x08, 0x00, 0x00, 0x12, 0x34, 0x56}, {0x08, 0x00, 0x00, 0x12, 0x34, 0x56}},
      {"Diagnostics other sub-function", {0x08, 0x00, 0x0A, 0x00, 0x00}, {0x08, 0x00, 0x0A, 0x00, 0x00}},
      {"Diagnostics without sub-function", {0x08, 0x00}, {0x88, 0x03}},
      // 0B Get Comm Event Counter, 0C Get Comm Event Log (the receive and send events of this very request)
      {"GetComEventCounter", {0x0B}, {0x0B, 0x00, 0x00, 0x00, 0x00}},
      {"GetComEventLog", {0x0C}, {0x0C, 0x07, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x80}},
      // 0F Write Multiple Coils
      {"WriteMultipleCoils", {0x0F, 0x00, 0x13, 0x00, 0x0A, 0x02, 0xCD, 0x01}, {0x0F, 0x00, 0x13, 0x00, 0x0A}},
      {"WriteMultipleCoils whole bytes",
       {0x0F, 0x00, 0x00, 0x00, 0x10, 0x02, 0x55, 0x55},
       {0x0F, 0x00, 0x00, 0x00, 0x10}},
      {"WriteMultipleCoils wrong byte count", {0x0F, 0x00, 0x13, 0x00, 0x0A, 0x01, 0xCD}, {0x8F, 0x03}},
      {"WriteMultipleCoils data missing", {0x0F, 0x00, 0x13, 0x00, 0x0A, 0x02, 0xCD}, {0x8F, 0x03}},
      {"WriteMultipleCoils past the end", {0x0F, 0x00, 0x1E, 0x00, 0x0A, 0x02, 0x00, 0x00}, {0x8F, 0x02}},
      {"WriteMultipleCoils none", {0x0F, 0x00, 0x13, 0x00, 0x00, 0x00}, {0x8F, 0x03}},
      {"WriteMultipleCoils too many", {0x0F, 0x00, 0x00, 0x07, 0xB1, 0xF7}, {0x8F, 0x03}},
      {"WriteMultipleCoils short request", {0x0F, 0x00, 0x13, 0x00}, {0x8F, 0x03}},
      // 10 Write Multiple Registers
      {"WriteMultipleRegisters",
       {0x10, 0x00, 0x01, 0x00, 0x02, 0x04, 0x00, 0x0A, 0x01, 0x02},
       {0x10, 0x00, 0x01, 0x00, 0x02}},
      {"WriteMultipleRegisters wrong byte count", {0x10, 0x00, 0x01, 0x00, 0x02, 0x03, 0x00, 0x0A, 0x01}, {0x90, 0x03}},
      {"WriteMultipleRegisters data missing", {0x10, 0x00, 0x01, 0x00, 0x02, 0x04, 0x00, 0x0A}, {0x90, 0x03}},
      {"WriteMultipleRegisters past the end", {0x10, 0x00, 0x13, 0x00, 0x02, 0x04, 0, 0, 0, 0}, {0x90, 0x02}},
      {"WriteMultipleRegisters none", {0x10, 0x00, 0x01, 0x00, 0x00, 0x00}, {0x90, 0x03}},
      {"WriteMultipleRegisters too many", {0x10, 0x00, 0x00, 0x00, 0x7C, 0xF8}, {0x90, 0x03}},
      {"WriteMultipleRegisters short request", {0x10, 0x00, 0x01, 0x00}, {0x90, 0x03}},
      // 11 Report Server ID: the id and "running"
      {"ReportSlaveID", {0x11}, {0x11, 0x02, 0x01, 0xFF}},
      // 14 Read File Record (nothing has been written yet)
      {"ReadFileRecord unknown file", {0x14, 0x07, 0x06, 0x00, 0x04, 0x00, 0x01, 0x00, 0x02}, {0x94, 0x02}},
      {"ReadFileRecord wrong reference type", {0x14, 0x07, 0x07, 0x00, 0x04, 0x00, 0x01, 0x00, 0x02}, {0x94, 0x03}},
      {"ReadFileRecord no data at all", {0x14}, {0x94, 0x03}},
      {"ReadFileRecord zero byte count", {0x14, 0x00}, {0x94, 0x03}},
      {"ReadFileRecord byte count not whole sub-requests",
       {0x14, 0x06, 0x06, 0x00, 0x04, 0x00, 0x01, 0x00},
       {0x94, 0x03}},
      {"ReadFileRecord data missing", {0x14, 0x07, 0x06, 0x00, 0x04, 0x00, 0x01, 0x00}, {0x94, 0x03}},
      {"ReadFileRecord more than a response can carry",
       {0x14, 0x07, 0x06, 0x00, 0x04, 0x00, 0x01, 0x00, 0x7E},
       {0x94, 0x03}},
      // 15 Write File Record
      {"WriteFileRecord",
       {0x15, 0x0D, 0x06, 0x00, 0x04, 0x00, 0x07, 0x00, 0x03, 0x06, 0xAF, 0x04, 0xBE, 0x10, 0x0D},
       {0x15, 0x0D, 0x06, 0x00, 0x04, 0x00, 0x07, 0x00, 0x03, 0x06, 0xAF, 0x04, 0xBE, 0x10, 0x0D}},
      {"WriteFileRecord no data at all", {0x15}, {0x95, 0x03}},
      {"WriteFileRecord zero byte count", {0x15, 0x00}, {0x95, 0x03}},
      {"WriteFileRecord data missing",
       {0x15, 0x0D, 0x06, 0x00, 0x04, 0x00, 0x07, 0x00, 0x03, 0x06, 0xAF},
       {0x95, 0x03}},
      {"WriteFileRecord incomplete header", {0x15, 0x05, 0x06, 0x00, 0x04, 0x00, 0x07}, {0x95, 0x03}},
      {"WriteFileRecord wrong reference type",
       {0x15, 0x09, 0x07, 0x00, 0x04, 0x00, 0x07, 0x00, 0x01, 0x06, 0xAF},
       {0x95, 0x03}},
      {"WriteFileRecord record data missing",
       {0x15, 0x09, 0x06, 0x00, 0x04, 0x00, 0x07, 0x00, 0x02, 0x06, 0xAF},
       {0x95, 0x03}},
      // 16 Mask Write Register: holding register 4 is 0x0104
      {"MaskWriteRegister", {0x16, 0x00, 0x04, 0x00, 0xF2, 0x00, 0x25}, {0x16, 0x00, 0x04, 0x00, 0xF2, 0x00, 0x25}},
      {"MaskWriteRegister unmapped", {0x16, 0x00, 0x64, 0x00, 0xF2, 0x00, 0x25}, {0x96, 0x02}},
      {"MaskWriteRegister short request", {0x16, 0x00, 0x04, 0x00, 0xF2, 0x00}, {0x96, 0x03}},
      // 17 Read/Write Multiple Registers
      {"ReadWriteMultipleRegisters",
       {0x17, 0x00, 0x03, 0x00, 0x02, 0x00, 0x0E, 0x00, 0x01, 0x02, 0x00, 0xFF},
       {0x17, 0x04, 0x01, 0x03, 0x01, 0x04}},
      {"ReadWriteMultipleRegisters writes before it reads",
       {0x17, 0x00, 0x0E, 0x00, 0x01, 0x00, 0x0E, 0x00, 0x01, 0x02, 0x00, 0xFF},
       {0x17, 0x02, 0x00, 0xFF}},
      {"ReadWriteMultipleRegisters wrong byte count",
       {0x17, 0x00, 0x03, 0x00, 0x02, 0x00, 0x0E, 0x00, 0x01, 0x03, 0x00, 0xFF},
       {0x97, 0x03}},
      {"ReadWriteMultipleRegisters data missing",
       {0x17, 0x00, 0x03, 0x00, 0x02, 0x00, 0x0E, 0x00, 0x01, 0x02, 0x00},
       {0x97, 0x03}},
      {"ReadWriteMultipleRegisters short request",
       {0x17, 0x00, 0x03, 0x00, 0x02, 0x00, 0x0E, 0x00, 0x01},
       {0x97, 0x03}},
      {"ReadWriteMultipleRegisters write unmapped",
       {0x17, 0x00, 0x03, 0x00, 0x02, 0x00, 0x64, 0x00, 0x01, 0x02, 0x00, 0xFF},
       {0x97, 0x02}},
      {"ReadWriteMultipleRegisters read unmapped",
       {0x17, 0x00, 0x64, 0x00, 0x02, 0x00, 0x0E, 0x00, 0x01, 0x02, 0x00, 0xFF},
       {0x97, 0x02}},
      {"ReadWriteMultipleRegisters reads too many",
       {0x17, 0x00, 0x00, 0x00, 0x7E, 0x00, 0x0E, 0x00, 0x01, 0x02, 0x00, 0xFF},
       {0x97, 0x03}},
      {"ReadWriteMultipleRegisters writes too many",
       {0x17, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x7A, 0xF4},
       {0x97, 0x03}},
      // 18 Read FIFO Queue
      {"ReadFIFOQueue", {0x18, 0x04, 0xDE}, {0x18, 0x00, 0x06, 0x00, 0x02, 0x01, 0xB8, 0x12, 0x84}},
      {"ReadFIFOQueue empty", {0x18, 0x06, 0x00}, {0x18, 0x00, 0x02, 0x00, 0x00}},
      {"ReadFIFOQueue over-full", {0x18, 0x05, 0x00}, {0x98, 0x03}},
      {"ReadFIFOQueue unknown", {0x18, 0x00, 0x01}, {0x98, 0x02}},
      {"ReadFIFOQueue short request", {0x18, 0x04}, {0x98, 0x03}},
      // Function codes the slave does not implement
      {"Unknown function code", {0x41, 0x01, 0x02}, {0xC1, 0x01}},
      {"ReadDeviceIdentification of a slave that was given none", {0x2B, 0x0E, 0x01, 0x00}, {0xAB, 0x01}},
      {"Encapsulated interface, another protocol", {0x2B, 0x0D, 0x00}, {0xAB, 0x01}},
      {"Function code 0", {0x00}, {0x80, 0x01}},
  };
  return cases;
}

/**
 * @brief Whether an RTU receiver can tell where this request ends.
 *
 * RTU frames have no length field: the length follows from the function code and its count fields. A request shorter
 * or longer than that never arrives as one frame, so a slave cannot answer it with an exception either.
 */
bool RtuCanDelimit(const Bytes &pdu) {
  const core::PduLength length = core::DeterminePduLength(core::Direction::kRequest, pdu, ByteOrder::BigEndian);
  return length.kind == core::PduLength::kUnknown ||
         (length.kind == core::PduLength::kKnown && length.size == pdu.size());
}

template <typename P>
class Slave : public ::testing::Test {
 protected:
  Slave() { Populate(slave); }

  /** @brief Run a request PDU through ProcessPdu(), the way an application with its own framing would. */
  Bytes Execute(const Bytes &request) { return slave.ProcessPdu(request); }

  /** @brief Deliver a framed request. @return What ProcessIncomingFrame() returned */
  bool Deliver(const Bytes &request, uint8_t unit_id = kUnit) {
    transport.Receive(P::Frame(unit_id, kTransaction, request));
    return slave.ProcessIncomingFrame(transport, kDeliverTimeoutMs);
  }
  /** @brief The nth response the slave has sent, decoded. */
  auto Sent(size_t index = 0) const {
    return index < transport.written.size() ? P::Unframe(transport.written[index], core::Direction::kResponse)
                                            : typename P::Message{};
  }

  /** @brief How long to wait for a frame that is not coming */
  static constexpr uint32_t kTimeoutMs = 10;
  /** @brief How long a whole frame may take to be read: it is all there, so only a slow machine gets near this */
  static constexpr uint32_t kDeliverTimeoutMs = 2000;
  ScriptedTransport transport;
  typename P::Slave slave{kUnit};
};

using Protocols = ::testing::Types<Rtu, Ascii, Tcp>;
TYPED_TEST_SUITE(Slave, Protocols);

}  // namespace

TYPED_TEST(Slave, AnswersEveryRequestThroughProcess) {
  for (const Case &test : Cases()) {
    SCOPED_TRACE(test.name);
    typename TypeParam::Slave slave(kUnit);
    Populate(slave);
    EXPECT_EQ(slave.ProcessPdu(test.request), test.response);
  }
}

TYPED_TEST(Slave, AnswersEveryRequestThroughATransport) {
  for (const Case &test : Cases()) {
    if (std::is_same_v<TypeParam, Rtu> && !RtuCanDelimit(test.request)) {
      continue;  // answered only when it arrives already delimited, as in the test above
    }
    SCOPED_TRACE(test.name);
    typename TypeParam::Slave slave(kUnit);
    Populate(slave);
    ScriptedTransport transport;
    transport.Receive(TypeParam::Frame(kUnit, kTransaction, test.request));

    EXPECT_TRUE(slave.ProcessIncomingFrame(transport, 10));
    ASSERT_EQ(transport.written.size(), 1U);
    const auto reply = TypeParam::Unframe(transport.written[0], core::Direction::kResponse);
    ASSERT_TRUE(reply.valid);
    EXPECT_EQ(reply.unit_id, kUnit);
    EXPECT_EQ(reply.pdu, test.response);
    if (!TypeParam::kSerial) {
      EXPECT_EQ(reply.transaction_id, kTransaction);
    }
  }
}

TEST(SlaveRtu, AShortRequestWithAValidChecksumIsNotAnswered) {
  // RTU has no length field: a read request is 8 bytes, so these 6 are the start of one that never completes
  ScriptedTransport transport;
  RtuSlave slave(kUnit);
  Populate(slave);
  transport.Receive(Rtu::Frame(kUnit, 0, {0x03, 0x00, 0x00}));
  EXPECT_FALSE(slave.ProcessIncomingFrame(transport, 10));
  EXPECT_TRUE(transport.written.empty());
}

TEST(SlaveRtu, OnlyMalformedRequestsCannotBeDelimited) {
  // What the previous test leaves out for RTU: every one is a request the slave answers with "illegal data value"
  // or "illegal function" when it is handed over as a PDU
  size_t skipped = 0;
  for (const Case &test : Cases()) {
    if (!RtuCanDelimit(test.request)) {
      SCOPED_TRACE(test.name);
      ++skipped;
      ASSERT_EQ(test.response.size(), 2U);
      EXPECT_TRUE(test.response[1] == 0x03 || test.response[1] == 0x01);
    }
  }
  EXPECT_GT(skipped, 0U);
  EXPECT_LT(skipped, Cases().size() / 3);
}

TYPED_TEST(Slave, WritesChangeTheData) {
  auto &slave = this->slave;
  this->Execute({0x05, 0x00, 0x04, 0xFF, 0x00});
  EXPECT_EQ(slave.GetCoil(4), true);
  this->Execute({0x05, 0x00, 0x03, 0x00, 0x00});
  EXPECT_EQ(slave.GetCoil(3), false);

  this->Execute({0x06, 0x00, 0x05, 0xAB, 0xCD});
  EXPECT_EQ(slave.GetHoldingRegister(5), 0xABCD);

  this->Execute({0x0F, 0x00, 0x13, 0x00, 0x0A, 0x02, 0xCD, 0x01});
  const std::vector<bool> expected{true, false, true, true, false, false, true, true, true, false};
  for (size_t i = 0; i < expected.size(); ++i) {
    EXPECT_EQ(slave.GetCoil(static_cast<uint16_t>(0x13 + i)), expected[i]) << i;
  }
  EXPECT_EQ(slave.GetCoil(0x12), true);  // the neighbours are untouched
  EXPECT_EQ(slave.GetCoil(0x1D), false);

  this->Execute({0x10, 0x00, 0x01, 0x00, 0x02, 0x04, 0x00, 0x0A, 0x01, 0x02});
  EXPECT_EQ(slave.GetHoldingRegister(0), 0x0100);
  EXPECT_EQ(slave.GetHoldingRegister(1), 0x000A);
  EXPECT_EQ(slave.GetHoldingRegister(2), 0x0102);
  EXPECT_EQ(slave.GetHoldingRegister(3), 0x0103);

  this->Execute({0x17, 0x00, 0x03, 0x00, 0x02, 0x00, 0x0E, 0x00, 0x01, 0x02, 0x00, 0xFF});
  EXPECT_EQ(slave.GetHoldingRegister(14), 0x00FF);

  // (0x0104 AND 0x00F2) OR (0x0025 AND NOT 0x00F2)
  this->Execute({0x16, 0x00, 0x04, 0x00, 0xF2, 0x00, 0x25});
  EXPECT_EQ(slave.GetHoldingRegister(4), 0x0005);
  // The example of the specification: 0x12 becomes 0x17
  slave.SetHoldingRegister(4, 0x0012);
  this->Execute({0x16, 0x00, 0x04, 0x00, 0xF2, 0x00, 0x25});
  EXPECT_EQ(slave.GetHoldingRegister(4), 0x0017);
}

TYPED_TEST(Slave, RejectedWritesChangeNothing) {
  auto &slave = this->slave;
  // Ranges that run past the end, although their first addresses exist
  EXPECT_EQ(this->Execute({0x0F, 0x00, 0x1E, 0x00, 0x0A, 0x02, 0x00, 0x00}), (Bytes{0x8F, 0x02}));
  EXPECT_EQ(slave.GetCoil(30), true);
  EXPECT_EQ(this->Execute({0x10, 0x00, 0x13, 0x00, 0x02, 0x04, 0xAA, 0xAA, 0xBB, 0xBB}), (Bytes{0x90, 0x02}));
  EXPECT_EQ(slave.GetHoldingRegister(19), 0x0113);
  // Invalid coil value, wrong byte counts
  EXPECT_EQ(this->Execute({0x05, 0x00, 0x03, 0x12, 0x34}), (Bytes{0x85, 0x03}));
  EXPECT_EQ(slave.GetCoil(3), true);
  EXPECT_EQ(this->Execute({0x10, 0x00, 0x01, 0x00, 0x02, 0x03, 0x00, 0x0A, 0x01}), (Bytes{0x90, 0x03}));
  EXPECT_EQ(slave.GetHoldingRegister(1), 0x0101);
  // A file write whose second record is malformed must not store the first
  EXPECT_EQ(this->Execute({0x15, 0x10, 0x06, 0x00, 0x04, 0x00, 0x07, 0x00, 0x01, 0x06, 0xAF, 0x07, 0x00, 0x04, 0x00,
                           0x08, 0x00, 0x00}),
            (Bytes{0x95, 0x03}));
  EXPECT_EQ(this->Execute({0x14, 0x07, 0x06, 0x00, 0x04, 0x00, 0x07, 0x00, 0x01}), (Bytes{0x94, 0x02}));
}

TYPED_TEST(Slave, ApplicationAccessToValues) {
  auto &slave = this->slave;
  EXPECT_TRUE(slave.SetHoldingRegister(19, 0xFFFF));
  EXPECT_EQ(slave.GetHoldingRegister(19), 0xFFFF);
  EXPECT_FALSE(slave.SetHoldingRegister(20, 1));
  EXPECT_FALSE(slave.GetHoldingRegister(20).has_value());
  EXPECT_TRUE(slave.SetInputRegister(9, 0x8000));
  EXPECT_FALSE(slave.SetInputRegister(10, 1));
  EXPECT_EQ(this->Execute({0x04, 0x00, 0x09, 0x00, 0x01}), (Bytes{0x04, 0x02, 0x80, 0x00}));
  EXPECT_TRUE(slave.SetCoil(31, true));
  EXPECT_FALSE(slave.SetCoil(32, true));
  EXPECT_FALSE(slave.GetCoil(32).has_value());
  EXPECT_TRUE(slave.SetDiscreteInput(0, true));
  EXPECT_FALSE(slave.SetDiscreteInput(16, true));
  EXPECT_EQ(this->Execute({0x02, 0x00, 0x00, 0x00, 0x01}), (Bytes{0x02, 0x01, 0x01}));

  // Spans need not be contiguous
  slave.AddHoldingRegisters({1000, 2});
  EXPECT_TRUE(slave.SetHoldingRegister(1001, 42));
  EXPECT_EQ(this->Execute({0x03, 0x03, 0xE8, 0x00, 0x02}), (Bytes{0x03, 0x04, 0x00, 0x00, 0x00, 0x2A}));
  EXPECT_EQ(this->Execute({0x03, 0x03, 0xE7, 0x00, 0x02}), (Bytes{0x83, 0x02}));
}

TYPED_TEST(Slave, FileRecordsAreKeptPerFileAndRecord) {
  const Bytes write{0x15, 0x0D, 0x06, 0x00, 0x04, 0x00, 0x07, 0x00, 0x03, 0x06, 0xAF, 0x04, 0xBE, 0x10, 0x0D};
  EXPECT_EQ(this->Execute(write), write);
  EXPECT_EQ(this->Execute({0x14, 0x07, 0x06, 0x00, 0x04, 0x00, 0x07, 0x00, 0x03}),
            (Bytes{0x14, 0x08, 0x07, 0x06, 0x06, 0xAF, 0x04, 0xBE, 0x10, 0x0D}));
  // Fewer registers than the record holds are fine; more are not, and neither is another record or file
  EXPECT_EQ(this->Execute({0x14, 0x07, 0x06, 0x00, 0x04, 0x00, 0x07, 0x00, 0x02}),
            (Bytes{0x14, 0x06, 0x05, 0x06, 0x06, 0xAF, 0x04, 0xBE}));
  EXPECT_EQ(this->Execute({0x14, 0x07, 0x06, 0x00, 0x04, 0x00, 0x07, 0x00, 0x04}), (Bytes{0x94, 0x02}));
  EXPECT_EQ(this->Execute({0x14, 0x07, 0x06, 0x00, 0x04, 0x00, 0x08, 0x00, 0x01}), (Bytes{0x94, 0x02}));
  EXPECT_EQ(this->Execute({0x14, 0x07, 0x06, 0x00, 0x05, 0x00, 0x07, 0x00, 0x01}), (Bytes{0x94, 0x02}));

  // Two records in one request, read back in the other order
  const Bytes two{0x15, 0x12, 0x06, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x11,
                  0x11, 0x06, 0x00, 0x02, 0x00, 0x09, 0x00, 0x01, 0x22, 0x22};
  EXPECT_EQ(this->Execute(two), two);
  EXPECT_EQ(
      this->Execute({0x14, 0x0E, 0x06, 0x00, 0x02, 0x00, 0x09, 0x00, 0x01, 0x06, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01}),
      (Bytes{0x14, 0x08, 0x03, 0x06, 0x22, 0x22, 0x03, 0x06, 0x11, 0x11}));
  // If one sub-request fails, the whole request does
  EXPECT_EQ(
      this->Execute({0x14, 0x0E, 0x06, 0x00, 0x02, 0x00, 0x09, 0x00, 0x01, 0x06, 0x00, 0x03, 0x00, 0x00, 0x00, 0x01}),
      (Bytes{0x94, 0x02}));
}

TYPED_TEST(Slave, LargestRequestsAndResponses) {
  auto &slave = this->slave;
  slave.AddHoldingRegisters({2000, 125});
  slave.AddCoils({2000, 2000});
  slave.SetHoldingRegister(2124, 0xBEEF);
  slave.SetCoil(3999, true);

  ASSERT_TRUE(this->Deliver({0x03, 0x07, 0xD0, 0x00, 0x7D}));
  auto reply = this->Sent(0);
  ASSERT_EQ(reply.pdu.size(), 252U);
  EXPECT_EQ(reply.pdu[1], 250);
  EXPECT_EQ(reply.pdu[250], 0xBE);
  EXPECT_EQ(reply.pdu[251], 0xEF);

  ASSERT_TRUE(this->Deliver({0x01, 0x07, 0xD0, 0x07, 0xD0}));
  reply = this->Sent(1);
  ASSERT_EQ(reply.pdu.size(), 252U);
  EXPECT_EQ(reply.pdu[251], 0x80);

  const Bytes write = supermb::test::Padded({0x10, 0x07, 0xD0, 0x00, 0x7B, 0xF6}, 6 + 246, 0x5A);
  ASSERT_TRUE(this->Deliver(write));
  EXPECT_EQ(this->Sent(2).pdu, (Bytes{0x10, 0x07, 0xD0, 0x00, 0x7B}));
  EXPECT_EQ(slave.GetHoldingRegister(2122), 0x5A5A);
  EXPECT_EQ(slave.GetHoldingRegister(2123), 0x0000);
}

TYPED_TEST(Slave, LittleEndianRegistersAndAddresses) {
  WireFormatOptions options;
  options.byte_order = ByteOrder::LittleEndian;
  typename TypeParam::Slave slave(kUnit, options);
  Populate(slave);
  EXPECT_EQ(slave.GetByteOrder(), ByteOrder::LittleEndian);
  EXPECT_EQ(slave.ProcessPdu(Bytes{0x03, 0x02, 0x00, 0x03, 0x00}),
            (Bytes{0x03, 0x06, 0x02, 0x01, 0x03, 0x01, 0x04, 0x01}));
  EXPECT_EQ(slave.ProcessPdu(Bytes{0x06, 0x05, 0x00, 0xCD, 0xAB}), (Bytes{0x06, 0x05, 0x00, 0xCD, 0xAB}));
  EXPECT_EQ(slave.GetHoldingRegister(5), 0xABCD);
}

// ---------------------------------------------------------------------------------------------------------------------
// 32-bit floats in pairs of holding registers
// ---------------------------------------------------------------------------------------------------------------------

TYPED_TEST(Slave, FloatRangeReadsAndWritesWholeFloats) {
  auto &slave = this->slave;
  slave.AddFloatRange(100, 4);
  EXPECT_TRUE(slave.SetFloat(0, 1.0F));   // 0x3F800000
  EXPECT_TRUE(slave.SetFloat(1, -2.5F));  // 0xC0200000
  EXPECT_FALSE(slave.SetFloat(2, 3.0F));

  EXPECT_EQ(this->Execute({0x03, 0x00, 0x64, 0x00, 0x04}),
            (Bytes{0x03, 0x08, 0x3F, 0x80, 0x00, 0x00, 0xC0, 0x20, 0x00, 0x00}));
  EXPECT_EQ(this->Execute({0x03, 0x00, 0x66, 0x00, 0x02}), (Bytes{0x03, 0x04, 0xC0, 0x20, 0x00, 0x00}));

  // 3.14159274 = 0x40490FDB
  EXPECT_EQ(this->Execute({0x10, 0x00, 0x64, 0x00, 0x02, 0x04, 0x40, 0x49, 0x0F, 0xDB}),
            (Bytes{0x10, 0x00, 0x64, 0x00, 0x02}));
  EXPECT_EQ(this->Execute({0x03, 0x00, 0x64, 0x00, 0x02}), (Bytes{0x03, 0x04, 0x40, 0x49, 0x0F, 0xDB}));

  // Read/write in one request: write the second float, read the first
  EXPECT_EQ(this->Execute({0x17, 0x00, 0x64, 0x00, 0x02, 0x00, 0x66, 0x00, 0x02, 0x04, 0x40, 0x00, 0x00, 0x00}),
            (Bytes{0x17, 0x04, 0x40, 0x49, 0x0F, 0xDB}));
  EXPECT_EQ(this->Execute({0x03, 0x00, 0x66, 0x00, 0x02}), (Bytes{0x03, 0x04, 0x40, 0x00, 0x00, 0x00}));
}

TYPED_TEST(Slave, FloatRangeRefusesHalfFloats) {
  auto &slave = this->slave;
  slave.AddFloatRange(100, 4);
  ASSERT_TRUE(slave.SetFloat(0, 1.0F));
  // Half a float cannot be written, neither with one request nor as part of a longer one
  EXPECT_EQ(this->Execute({0x06, 0x00, 0x64, 0x12, 0x34}), (Bytes{0x86, 0x02}));
  EXPECT_EQ(this->Execute({0x10, 0x00, 0x65, 0x00, 0x01, 0x02, 0x12, 0x34}), (Bytes{0x90, 0x02}));
  EXPECT_EQ(this->Execute({0x10, 0x00, 0x66, 0x00, 0x04, 0x08, 1, 2, 3, 4, 5, 6, 7, 8}), (Bytes{0x90, 0x02}));
  EXPECT_EQ(this->Execute({0x16, 0x00, 0x64, 0x00, 0x00, 0xFF, 0xFF}), (Bytes{0x96, 0x02}));
  EXPECT_EQ(this->Execute({0x03, 0x00, 0x64, 0x00, 0x02}), (Bytes{0x03, 0x04, 0x3F, 0x80, 0x00, 0x00}));
  // Nor read
  EXPECT_EQ(this->Execute({0x03, 0x00, 0x64, 0x00, 0x01}), (Bytes{0x83, 0x02}));
  EXPECT_EQ(this->Execute({0x03, 0x00, 0x66, 0x00, 0x04}), (Bytes{0x83, 0x02}));

  // A range must hold whole floats to exist at all
  typename TypeParam::Slave other(kUnit);
  other.AddFloatRange(100, 3);
  EXPECT_FALSE(other.SetFloat(0, 1.0F));
  other.AddFloatRange(100, 0);
  EXPECT_FALSE(other.SetFloat(0, 1.0F));
}

TYPED_TEST(Slave, FloatWordOrder) {
  WireFormatOptions options;
  options.word_order = WordOrder::LowWordFirst;
  typename TypeParam::Slave slave(kUnit, options);
  slave.AddFloatRange(0, 2);
  ASSERT_TRUE(slave.SetFloat(0, 1.0F));
  EXPECT_EQ(slave.ProcessPdu(Bytes{0x03, 0x00, 0x00, 0x00, 0x02}), (Bytes{0x03, 0x04, 0x00, 0x00, 0x3F, 0x80}));
}

// ---------------------------------------------------------------------------------------------------------------------
// Counters and the event log
// ---------------------------------------------------------------------------------------------------------------------

TYPED_TEST(Slave, CountsSuccessfulRequestsOnly) {
  this->Execute({0x03, 0x00, 0x00, 0x00, 0x01});
  this->Execute({0x06, 0x00, 0x00, 0x00, 0x01});
  this->Execute({0x03, 0x00, 0x64, 0x00, 0x01});  // exception
  this->Execute({0x41});                          // exception
  EXPECT_EQ(this->Execute({0x0B}), (Bytes{0x0B, 0x00, 0x00, 0x00, 0x02}));
  // Asking for the counter or the log does not count either
  this->Execute({0x0C});
  EXPECT_EQ(this->Execute({0x0B}), (Bytes{0x0B, 0x00, 0x00, 0x00, 0x02}));
}

TYPED_TEST(Slave, EventLogKeepsTheLatest64Events) {
  // One request: status, event count 1, message count 2 (this one included), then newest first:
  // this request received, the read sent, the read received
  this->Execute({0x03, 0x00, 0x00, 0x00, 0x01});
  EXPECT_EQ(this->Execute({0x0C}), (Bytes{0x0C, 0x09, 0x00, 0x00, 0x00, 0x01, 0x00, 0x02, 0x80, 0x40, 0x80}));
  // An exception is logged as such
  this->Execute({0x03, 0x00, 0x64, 0x00, 0x01});
  EXPECT_EQ(this->Execute({0x0C}),
            (Bytes{0x0C, 0x0D, 0x00, 0x00, 0x00, 0x01, 0x00, 0x04, 0x80, 0x41, 0x80, 0x40, 0x80, 0x40, 0x80}));

  for (int i = 0; i < 100; ++i) {
    this->Execute({0x07});
  }
  const Bytes log = this->Execute({0x0C});
  ASSERT_EQ(log.size(), 2U + 6U + 64U);
  EXPECT_EQ(log[1], 70);
  EXPECT_EQ(log[4], 0);
  EXPECT_EQ(log[5], 101);  // events
  EXPECT_EQ(log[7], 105);  // messages
  EXPECT_EQ(log[8], 0x80);
  EXPECT_EQ(log[9], 0x40);

  // The same through a transport: the log fits a frame of every protocol
  ASSERT_TRUE(this->Deliver({0x0C}));
  EXPECT_EQ(this->Sent(0).pdu.size(), 72U);
}

// ---------------------------------------------------------------------------------------------------------------------
// Frames: what is answered, what is ignored, and what a transport can do to them
// ---------------------------------------------------------------------------------------------------------------------

TYPED_TEST(Slave, NothingToReadIsNotAnError) {
  EXPECT_FALSE(this->slave.ProcessIncomingFrame(this->transport, this->kTimeoutMs));
  EXPECT_FALSE(this->slave.Poll(this->transport));
  EXPECT_TRUE(this->transport.written.empty());
}

TYPED_TEST(Slave, PollServesARequestThatIsWaiting) {
  this->transport.Receive(TypeParam::Frame(kUnit, kTransaction, {0x03, 0x00, 0x02, 0x00, 0x01}));
  EXPECT_TRUE(this->slave.Poll(this->transport));
  EXPECT_EQ(this->Sent(0).pdu, (Bytes{0x03, 0x02, 0x01, 0x02}));
  EXPECT_FALSE(this->slave.Poll(this->transport));
}

TYPED_TEST(Slave, IgnoresFramesForOtherUnits) {
  EXPECT_FALSE(this->Deliver({0x06, 0x00, 0x05, 0xAB, 0xCD}, 2));
  EXPECT_TRUE(this->transport.written.empty());
  EXPECT_EQ(this->slave.GetHoldingRegister(5), 0x0105);
  // and still answers its own
  EXPECT_TRUE(this->Deliver({0x06, 0x00, 0x05, 0xAB, 0xCD}));
  EXPECT_EQ(this->transport.written.size(), 1U);
}

TYPED_TEST(Slave, SetIdChangesWhatItAnswersTo) {
  auto &slave = this->slave;
  EXPECT_EQ(slave.GetId(), kUnit);
  slave.SetId(7);
  EXPECT_EQ(slave.GetId(), 7);
  EXPECT_FALSE(this->Deliver({0x11}, kUnit));
  ASSERT_TRUE(this->Deliver({0x11}, 7));
  EXPECT_EQ(this->Sent(0).unit_id, 7);
  EXPECT_EQ(this->Sent(0).pdu, (Bytes{0x11, 0x02, 0x07, 0xFF}));
}

TYPED_TEST(Slave, UnitZeroIsABroadcastOnSerialLinesOnly) {
  if (TypeParam::kSerial) {
    // A broadcast write is carried out and not answered
    EXPECT_TRUE(this->Deliver({0x06, 0x00, 0x05, 0xAB, 0xCD}, 0));
    EXPECT_EQ(this->slave.GetHoldingRegister(5), 0xABCD);
    EXPECT_TRUE(this->Deliver({0x0F, 0x00, 0x00, 0x00, 0x02, 0x01, 0x02}, 0));
    EXPECT_EQ(this->slave.GetCoil(0), false);
    EXPECT_EQ(this->slave.GetCoil(1), true);
    EXPECT_TRUE(this->Deliver({0x05, 0x00, 0x02, 0xFF, 0x00}, 0));
    EXPECT_EQ(this->slave.GetCoil(2), true);
    EXPECT_TRUE(this->Deliver({0x10, 0x00, 0x01, 0x00, 0x02, 0x04, 0x00, 0x0A, 0x01, 0x02}, 0));
    EXPECT_EQ(this->slave.GetHoldingRegister(1), 0x000A);
    EXPECT_EQ(this->slave.GetHoldingRegister(2), 0x0102);
    EXPECT_TRUE(this->Deliver({0x15, 0x0B, 0x06, 0x00, 0x04, 0x00, 0x07, 0x00, 0x02, 0x06, 0xAF, 0x04, 0xBE}, 0));
    EXPECT_EQ(this->Execute({0x14, 0x07, 0x06, 0x00, 0x04, 0x00, 0x07, 0x00, 0x02}),
              (Bytes{0x14, 0x06, 0x05, 0x06, 0x06, 0xAF, 0x04, 0xBE}));
    // A broadcast read makes no sense and is ignored
    EXPECT_FALSE(this->Deliver({0x03, 0x00, 0x00, 0x00, 0x01}, 0));
    EXPECT_FALSE(this->Deliver({0x01, 0x00, 0x00, 0x00, 0x01}, 0));
    EXPECT_FALSE(this->Deliver({0x07}, 0));
    EXPECT_FALSE(this->Deliver({0x18, 0x04, 0xDE}, 0));
    EXPECT_FALSE(this->Deliver({0x11}, 0));
    EXPECT_TRUE(this->transport.written.empty());
    // 255 is just another unit
    EXPECT_FALSE(this->Deliver({0x03, 0x00, 0x00, 0x00, 0x01}, 0xFF));
  } else {
    // Over TCP the connection already says which device is meant: 0 and 255 are this one, and both are answered
    for (uint8_t unit_id : {uint8_t{0}, uint8_t{0xFF}}) {
      SCOPED_TRACE(unit_id);
      const size_t index = this->transport.written.size();
      ASSERT_TRUE(this->Deliver({0x03, 0x00, 0x02, 0x00, 0x01}, unit_id));
      EXPECT_EQ(this->Sent(index).unit_id, unit_id);
      EXPECT_EQ(this->Sent(index).pdu, (Bytes{0x03, 0x02, 0x01, 0x02}));
      ASSERT_TRUE(this->Deliver({0x06, 0x00, 0x05, 0xAB, unit_id}, unit_id));
      EXPECT_EQ(this->Sent(index + 1).pdu, (Bytes{0x06, 0x00, 0x05, 0xAB, unit_id}));
    }
    EXPECT_FALSE(this->Deliver({0x03, 0x00, 0x02, 0x00, 0x01}, 2));
  }
}

TEST(SlaveTcp, CanAnswerEveryUnitId) {
  ScriptedTransport transport;
  TcpSlave slave(kUnit);
  Populate(slave);
  EXPECT_FALSE(slave.GetAcceptAnyUnitId());
  slave.SetAcceptAnyUnitId(true);
  EXPECT_TRUE(slave.GetAcceptAnyUnitId());
  for (uint8_t unit_id : {uint8_t{0}, uint8_t{1}, uint8_t{2}, uint8_t{100}, uint8_t{247}, uint8_t{255}}) {
    SCOPED_TRACE(unit_id);
    transport.Receive(Tcp::Frame(unit_id, kTransaction, {0x03, 0x00, 0x02, 0x00, 0x01}));
    ASSERT_TRUE(slave.ProcessIncomingFrame(transport, 10));
    const auto reply = Tcp::Unframe(transport.written.back(), core::Direction::kResponse);
    EXPECT_EQ(reply.unit_id, unit_id);  // the reply carries the id the client used
    EXPECT_EQ(reply.pdu, (Bytes{0x03, 0x02, 0x01, 0x02}));
  }
  slave.SetAcceptAnyUnitId(false);
  transport.Receive(Tcp::Frame(2, kTransaction, {0x03, 0x00, 0x02, 0x00, 0x01}));
  EXPECT_FALSE(slave.ProcessIncomingFrame(transport, 10));
}

TYPED_TEST(Slave, DamagedFramesAreNotAnswered) {
  Bytes frame = TypeParam::Frame(kUnit, kTransaction, {0x06, 0x00, 0x05, 0xAB, 0xCD});
  if (TypeParam::kSerial) {
    frame[frame.size() - 3] ^= 0x01;  // a bit error the checksum catches (for ASCII: a different valid digit)
  } else {
    frame[2] = 0x01;  // TCP has no checksum; a protocol id that is not Modbus
  }
  this->transport.Receive(frame);
  EXPECT_FALSE(this->slave.ProcessIncomingFrame(this->transport, this->kTimeoutMs));
  EXPECT_FALSE(this->slave.Poll(this->transport));
  EXPECT_TRUE(this->transport.written.empty());
  EXPECT_EQ(this->slave.GetHoldingRegister(5), 0x0105);

  // The damage does not outlast the frame
  EXPECT_TRUE(this->Deliver({0x06, 0x00, 0x05, 0xAB, 0xCD}));
  EXPECT_EQ(this->slave.GetHoldingRegister(5), 0xABCD);
}

TYPED_TEST(Slave, IncompleteFramesTimeOut) {
  const Bytes frame = TypeParam::Frame(kUnit, kTransaction, {0x06, 0x00, 0x05, 0xAB, 0xCD});
  this->transport.Receive(Bytes(frame.begin(), frame.end() - 2));
  EXPECT_FALSE(this->slave.ProcessIncomingFrame(this->transport, this->kTimeoutMs));
  EXPECT_TRUE(this->transport.written.empty());
}

TYPED_TEST(Slave, FramesMayArriveByteByByte) {
  this->transport.chunk = 1;
  EXPECT_TRUE(this->Deliver({0x10, 0x00, 0x01, 0x00, 0x02, 0x04, 0x00, 0x0A, 0x01, 0x02}));
  EXPECT_EQ(this->Sent(0).pdu, (Bytes{0x10, 0x00, 0x01, 0x00, 0x02}));
}

TYPED_TEST(Slave, RequestsSentBackToBackAreServedInTurn) {
  Bytes stream = TypeParam::Frame(kUnit, 1, {0x06, 0x00, 0x05, 0x00, 0x01});
  const Bytes second = TypeParam::Frame(kUnit, 2, {0x03, 0x00, 0x05, 0x00, 0x01});
  stream.insert(stream.end(), second.begin(), second.end());
  this->transport.Receive(stream);
  EXPECT_TRUE(this->slave.ProcessIncomingFrame(this->transport, this->kTimeoutMs));
  EXPECT_TRUE(this->slave.ProcessIncomingFrame(this->transport, this->kTimeoutMs));
  ASSERT_EQ(this->transport.written.size(), 2U);
  EXPECT_EQ(this->Sent(1).pdu, (Bytes{0x03, 0x02, 0x00, 0x01}));
  if (!TypeParam::kSerial) {
    EXPECT_EQ(this->Sent(0).transaction_id, 1);
    EXPECT_EQ(this->Sent(1).transaction_id, 2);
  }
}

TYPED_TEST(Slave, AFailedWriteIsReported) {
  this->transport.fail_write = true;
  EXPECT_FALSE(this->Deliver({0x03, 0x00, 0x00, 0x00, 0x01}));
  this->transport.fail_write = false;
  // The reply was handed to the transport; a failing flush does not make the request unprocessed
  this->transport.fail_flush = true;
  EXPECT_TRUE(this->Deliver({0x03, 0x00, 0x00, 0x00, 0x01}));
}

TYPED_TEST(Slave, ExceptionsAreFramedLikeResponses) {
  ASSERT_TRUE(this->Deliver({0x03, 0x00, 0x64, 0x00, 0x01}));
  const auto reply = this->Sent(0);
  ASSERT_TRUE(reply.valid);
  EXPECT_EQ(reply.unit_id, kUnit);
  EXPECT_EQ(reply.pdu, (Bytes{0x83, 0x02}));
}

TYPED_TEST(Slave, ARangeAcrossAHoleIsRefused) {
  this->slave.AddHoldingRegisters({30, 5});
  EXPECT_EQ(this->Execute({0x03, 0x00, 0x13, 0x00, 0x0C}), (Bytes{0x83, 0x02}));  // 19 to 30: both ends exist
  EXPECT_EQ(this->Execute({0x03, 0x00, 0x1E, 0x00, 0x05}).size(), 12U);           // 30 to 34
}

TYPED_TEST(Slave, OverlappingRangesFormTheirUnionAndKeepTheirValues) {
  typename TypeParam::Slave slave(kUnit);
  slave.AddHoldingRegisters({0, 10});
  ASSERT_TRUE(slave.SetHoldingRegister(7, 0x0707));
  slave.AddHoldingRegisters({5, 10});
  Bytes expected = supermb::test::Padded({0x03, 0x1E}, 32, 0x00);
  expected[2 + 14] = 0x07;
  expected[2 + 15] = 0x07;
  EXPECT_EQ(slave.ProcessPdu(Bytes{0x03, 0x00, 0x00, 0x00, 0x0F}), expected);
  EXPECT_EQ(slave.ProcessPdu(Bytes{0x03, 0x00, 0x00, 0x00, 0x10}), (Bytes{0x83, 0x02}));
}

TYPED_TEST(Slave, WritesToReadOnlyTablesAreRefused) {
  // The same addresses exist, but only as input registers and discrete inputs
  typename TypeParam::Slave slave(kUnit);
  slave.AddInputRegisters({0, 10});
  slave.AddDiscreteInputs({0, 10});
  EXPECT_EQ(slave.ProcessPdu(Bytes{0x06, 0x00, 0x00, 0x00, 0x64}), (Bytes{0x86, 0x02}));
  EXPECT_EQ(slave.ProcessPdu(Bytes{0x05, 0x00, 0x00, 0xFF, 0x00}), (Bytes{0x85, 0x02}));
}

TYPED_TEST(Slave, AFullFifoQueueIsReadable) {
  std::vector<uint16_t> queue;
  Bytes expected{0x18, 0x00, 0x40, 0x00, 0x1F};  // 31 entries: the most a response can carry
  for (uint8_t i = 0; i < 31; ++i) {
    queue.push_back(static_cast<uint16_t>(i * 0x0101));
    expected.insert(expected.end(), {i, i});
  }
  this->slave.SetFIFOQueue(0, queue);
  EXPECT_EQ(this->Execute({0x18, 0x00, 0x00}), expected);
}

TYPED_TEST(Slave, CoilsWrittenInWholeBytesReadBackTheSame) {
  EXPECT_EQ(this->Execute({0x0F, 0x00, 0x00, 0x00, 0x10, 0x02, 0x55, 0x55}), (Bytes{0x0F, 0x00, 0x00, 0x00, 0x10}));
  EXPECT_EQ(this->Execute({0x01, 0x00, 0x00, 0x00, 0x10}), (Bytes{0x01, 0x02, 0x55, 0x55}));
}

TYPED_TEST(Slave, SlavesDoNotShareData) {
  typename TypeParam::Slave other(kUnit);
  Populate(other);
  EXPECT_EQ(this->Execute({0x06, 0x00, 0x00, 0x11, 0x11}).size(), 5U);
  EXPECT_EQ(other.ProcessPdu(Bytes{0x06, 0x00, 0x00, 0x22, 0x22}).size(), 5U);
  EXPECT_EQ(this->Execute({0x03, 0x00, 0x00, 0x00, 0x01}), (Bytes{0x03, 0x02, 0x11, 0x11}));
  EXPECT_EQ(other.ProcessPdu(Bytes{0x03, 0x00, 0x00, 0x00, 0x01}), (Bytes{0x03, 0x02, 0x22, 0x22}));
}

TYPED_TEST(Slave, FloatRangeOverOrdinaryRegistersAnswersWholeFloatReads) {
  typename TypeParam::Slave slave(kUnit);
  slave.AddHoldingRegisters({0, 20});
  slave.AddFloatRange(0, 4);
  ASSERT_TRUE(slave.SetFloat(0, 3.14F));
  ASSERT_TRUE(slave.SetFloat(1, 2.718F));
  EXPECT_EQ(slave.ProcessPdu(Bytes{0x03, 0x00, 0x00, 0x00, 0x04}),
            (Bytes{0x03, 0x08, 0x40, 0x48, 0xF5, 0xC3, 0x40, 0x2D, 0xF3, 0xB6}));
}

TYPED_TEST(Slave, RefusesMoreFileRecordsThanARequestCanHold) {
  Bytes request{0x14, 252};  // 36 sub-requests; 35 is the most a request can carry
  for (int i = 0; i < 36; ++i) {
    request.insert(request.end(), {0x06, 0x00, 0x04, 0x00, 0x01, 0x00, 0x01});
  }
  EXPECT_EQ(this->Execute(request), (Bytes{0x94, 0x03}));
}

// ---------------------------------------------------------------------------------------------------------------------
// ProcessPdu(): for applications with their own framing
// ---------------------------------------------------------------------------------------------------------------------

TYPED_TEST(Slave, IdentifiesItself) {
  auto &slave = this->slave;
  EXPECT_TRUE(slave.SetDeviceIdentification(core::device_id::kVendorName, "Acme"));
  EXPECT_TRUE(slave.SetDeviceIdentification(core::device_id::kProductCode, "X1"));
  EXPECT_TRUE(slave.SetDeviceIdentification(core::device_id::kMajorMinorRevision, "1.0"));
  const Bytes basic{0x2B, 0x0E, 0x01, 0x81, 0x00, 0x00, 0x03,  //
                    0x00, 0x04, 'A',  'c',  'm',  'e',         //
                    0x01, 0x02, 'X',  '1',                     //
                    0x02, 0x03, '1',  '.',  '0'};
  EXPECT_EQ(this->Execute({0x2B, 0x0E, 0x01, 0x00}), basic);

  // Over the wire as well: RTU has to know where the request ends
  ASSERT_TRUE(this->Deliver({0x2B, 0x0E, 0x01, 0x00}));
  EXPECT_EQ(this->Sent().pdu, basic);

  // Optional objects and the device's own raise what it says it has
  EXPECT_TRUE(slave.SetDeviceIdentification(core::device_id::kProductName, "Pump"));
  EXPECT_EQ(this->Execute({0x2B, 0x0E, 0x01, 0x00})[3], 0x82);
  EXPECT_TRUE(slave.SetDeviceIdentification(0x80, std::string(244, 'x')));
  EXPECT_EQ(this->Execute({0x2B, 0x0E, 0x01, 0x00})[3], 0x83);
  EXPECT_EQ(this->Execute({0x2B, 0x0E, 0x04, 0x04}),
            (Bytes{0x2B, 0x0E, 0x04, 0x83, 0x00, 0x00, 0x01, 0x04, 0x04, 'P', 'u', 'm', 'p'}));
  EXPECT_EQ(this->Execute({0x2B, 0x0E, 0x04, 0x80}).size(), core::kMaxPduSize);
  EXPECT_EQ(this->Execute({0x2B, 0x0E, 0x04, 0x05}), (Bytes{0xAB, 0x02}));
  EXPECT_EQ(this->Execute({0x2B, 0x0E, 0x07, 0x00}), (Bytes{0xAB, 0x03}));

  // A value can be replaced
  EXPECT_TRUE(slave.SetDeviceIdentification(core::device_id::kProductCode, "X2"));
  EXPECT_EQ(this->Execute({0x2B, 0x0E, 0x04, 0x01}),
            (Bytes{0x2B, 0x0E, 0x04, 0x83, 0x00, 0x00, 0x01, 0x01, 0x02, 'X', '2'}));

  // What cannot be an object is refused and changes nothing
  EXPECT_FALSE(slave.SetDeviceIdentification(0x07, "reserved"));
  EXPECT_FALSE(slave.SetDeviceIdentification(0x7F, "reserved"));
  EXPECT_FALSE(slave.SetDeviceIdentification(0x81, std::string(245, 'x')));
  EXPECT_EQ(this->Execute({0x2B, 0x0E, 0x04, 0x81}), (Bytes{0xAB, 0x02}));
}

TYPED_TEST(Slave, AMasterReadsItsIdentification) {
  // The library's master against the library's slave, through a transport that hands each side what the other wrote
  typename TypeParam::Slave slave(kUnit);
  slave.SetDeviceIdentification(core::device_id::kVendorName, std::string(200, 'v'));
  slave.SetDeviceIdentification(core::device_id::kProductCode, "X1");
  slave.SetDeviceIdentification(core::device_id::kMajorMinorRevision, std::string(240, 'r'));
  slave.SetDeviceIdentification(core::device_id::kModelName, "M5");
  slave.SetDeviceIdentification(0xC0, "own");

  ScriptedTransport to_master;
  // Each request is answered by the slave before the master reads
  struct Link : public PollingTransport {
    Link(typename TypeParam::Slave &device, ScriptedTransport &line)
        : device_(device),
          line_(line) {}
    int ReadAvailable(core::ByteSpan buffer) override { return line_.ReadAvailable(buffer); }
    int Write(core::ByteView data) override {
      ScriptedTransport to_slave;
      to_slave.Receive(Bytes(data.begin(), data.end()));
      (void)device_.ProcessIncomingFrame(to_slave, 2000);
      for (const Bytes &frame : to_slave.written) {
        line_.Receive(frame);
      }
      return static_cast<int>(data.size());
    }
    typename TypeParam::Slave &device_;
    ScriptedTransport &line_;
  } link(slave, to_master);

  typename TypeParam::Master master(link);
  const auto basic = master.ReadDeviceIdentification(kUnit);
  ASSERT_TRUE(basic.has_value());
  EXPECT_EQ(basic->conformity_level, 3);
  EXPECT_TRUE(basic->individual_access);
  EXPECT_EQ(basic->objects,
            (std::map<uint8_t, std::string>{{0, std::string(200, 'v')}, {1, "X1"}, {2, std::string(240, 'r')}}));

  const auto all = master.ReadDeviceIdentification(kUnit, core::DeviceIdCode::kExtended);
  ASSERT_TRUE(all.has_value());
  EXPECT_EQ(all->objects.size(), 5U);
  EXPECT_EQ(all->Get(core::device_id::kModelName), "M5");
  EXPECT_EQ(all->Get(0xC0), "own");

  const auto model = master.ReadDeviceIdentificationObject(kUnit, core::device_id::kModelName);
  ASSERT_TRUE(model.has_value());
  EXPECT_EQ(*model, "M5");
  EXPECT_EQ(master.ReadDeviceIdentificationObject(kUnit, core::device_id::kVendorUrl).exception(),
            ExceptionCode::kIllegalDataAddress);

  typename TypeParam::Slave anonymous(kUnit);
  Link silent(anonymous, to_master);
  typename TypeParam::Master other(silent);
  EXPECT_EQ(other.ReadDeviceIdentification(kUnit).exception(), ExceptionCode::kIllegalFunction);
}

TYPED_TEST(Slave, ProcessPduReturnsTheResponsePdu) {
  EXPECT_EQ(this->slave.ProcessPdu(Bytes{0x03, 0x00, 0x02, 0x00, 0x01}), (Bytes{0x03, 0x02, 0x01, 0x02}));
  EXPECT_EQ(this->slave.ProcessPdu(Bytes{0x03, 0x00, 0x64, 0x00, 0x01}), (Bytes{0x83, 0x02}));  // no such address
  EXPECT_EQ(this->slave.ProcessPdu(Bytes{0x06, 0x00, 0x05, 0xAB, 0xCD}), (Bytes{0x06, 0x00, 0x05, 0xAB, 0xCD}));
  EXPECT_EQ(this->slave.GetHoldingRegister(5), 0xABCD);
  EXPECT_EQ(this->slave.ProcessPdu(Bytes{0x41}), (Bytes{0xC1, 0x01}));  // no such function
  EXPECT_TRUE(this->slave.ProcessPdu(Bytes{}).empty());                 // not a request at all
}
