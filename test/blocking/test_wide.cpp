// Wide registers (32 bits at one address, as in Enron Modbus) in the blocking masters and slaves.
#include <array>
#include <cstdint>
#include <gtest/gtest.h>
#include <vector>
#include "../support/test_support.hpp"

using namespace supermb;        // NOLINT(google-build-using-namespace)
using namespace supermb::test;  // NOLINT(google-build-using-namespace)
using core::Status;

namespace {

constexpr uint8_t kUnit = 1;

/** @brief A slave behind a transport: what the master writes, the slave reads, and the other way round. */
template <typename SlaveT>
class DirectTransport final : public PollingTransport {
 public:
  explicit DirectTransport(SlaveT &slave)
      : slave_(slave) {}
  int ReadAvailable(core::ByteSpan buffer) override { return to_master_.ReadAvailable(buffer); }
  int Write(core::ByteView data) override {
    to_slave_.written.clear();
    to_slave_.Receive(Bytes(data.begin(), data.end()));
    slave_.Poll(to_slave_);
    for (const Bytes &reply : to_slave_.written) {
      to_master_.Receive(reply);
    }
    return static_cast<int>(data.size());
  }
  bool Flush() override { return true; }

 private:
  SlaveT &slave_;
  ScriptedTransport to_slave_;
  ScriptedTransport to_master_;
};

template <typename Protocol>
class WideRegisters : public ::testing::Test {
 protected:
  using SlaveT = typename Protocol::Slave;
  using MasterT = typename Protocol::Master;

  static void Populate(SlaveT &slave) {
    slave.AddHoldingRegisters({3001, 10});
    slave.AddWideHoldingRegisters({5001, 10});
    slave.AddWideHoldingRegisters({7001, 100});
    slave.AddWideInputRegisters({7001, 10});
  }
};

using Protocols = ::testing::Types<Rtu, Ascii, Tcp>;
TYPED_TEST_SUITE(WideRegisters, Protocols);

}  // namespace

TYPED_TEST(WideRegisters, MasterAndSlaveAgree) {
  for (const WordOrder word_order : {WordOrder::HighWordFirst, WordOrder::LowWordFirst}) {
    WireFormatOptions options;
    options.word_order = word_order;
    typename TypeParam::Slave slave(kUnit, options);
    this->Populate(slave);
    DirectTransport<typename TypeParam::Slave> transport(slave);
    typename TypeParam::Master master(transport, options);

    EXPECT_TRUE(master.WriteSingleWideRegister(kUnit, 5001, 0x12345678));
    EXPECT_EQ(slave.GetWideHoldingRegister(5001), 0x12345678U);
    EXPECT_TRUE(master.WriteMultipleWideRegisters(kUnit, 5002, std::array<uint32_t, 2>{1, 0xFFFFFFFF}));
    EXPECT_EQ(master.ReadWideHoldingRegisters(kUnit, 5001, 3), (std::vector<uint32_t>{0x12345678, 1, 0xFFFFFFFF}));

    EXPECT_TRUE(master.WriteSingleWideFloat(kUnit, 7001, 2000.0F));
    EXPECT_EQ(slave.GetWideHoldingFloat(7001), 2000.0F);
    EXPECT_TRUE(master.WriteMultipleWideFloats(kUnit, 7002, std::array<float, 2>{-2.5F, 0.1F}));
    EXPECT_EQ(master.ReadWideFloats(kUnit, 7001, 3), (std::vector<float>{2000.0F, -2.5F, 0.1F}));

    EXPECT_TRUE(slave.SetWideInputRegister(7001, 9));
    EXPECT_TRUE(slave.SetWideInputFloat(7002, 1.0F));
    EXPECT_EQ(master.ReadWideInputRegisters(kUnit, 7001, 2), (std::vector<uint32_t>{9, 0x3F800000}));

    // And registers of 16 bits next to them
    EXPECT_TRUE(master.WriteSingleRegister(kUnit, 3001, 0xABCD));
    EXPECT_EQ(slave.GetHoldingRegister(3001), 0xABCD);
    EXPECT_EQ(slave.Counters().bad_frames, 0U);
  }
}

TYPED_TEST(WideRegisters, WhatTheSlaveRefuses) {
  typename TypeParam::Slave slave(kUnit);
  this->Populate(slave);
  // Past the last one, from 32-bit registers into others and the reverse, and an address nobody added
  EXPECT_EQ(slave.ProcessPdu(Bytes{0x03, 0x13, 0x92, 0x00, 0x02}), (Bytes{0x83, 0x02}));
  EXPECT_EQ(slave.ProcessPdu(Bytes{0x10, 0x13, 0x92, 0x00, 0x02, 0x08, 0, 0, 0, 1, 0, 0, 0, 2}), (Bytes{0x90, 0x02}));
  EXPECT_EQ(slave.GetWideHoldingRegister(5010), 0U);
  EXPECT_EQ(slave.ProcessPdu(Bytes{0x04, 0x1B, 0x62, 0x00, 0x02}), (Bytes{0x84, 0x02}));
  EXPECT_EQ(slave.ProcessPdu(Bytes{0x03, 0x13, 0x88, 0x00, 0x02}), (Bytes{0x83, 0x02}));
  EXPECT_FALSE(slave.SetWideHoldingRegister(5011, 1));
  EXPECT_FALSE(slave.SetWideHoldingFloat(6000, 1));
  EXPECT_FALSE(slave.GetWideHoldingRegister(5011).has_value());
  EXPECT_FALSE(slave.GetWideHoldingFloat(5011).has_value());

  DirectTransport<typename TypeParam::Slave> transport(slave);
  typename TypeParam::Master master(transport);
  const auto refused = master.ReadWideFloats(kUnit, 7100, 2);
  EXPECT_EQ(refused.status(), Status::kException);
  EXPECT_EQ(refused.exception(), ExceptionCode::kIllegalDataAddress);
  EXPECT_EQ(master.ReadWideHoldingRegisters(kUnit, 5001, 63).status(), Status::kInvalidArgument);
  EXPECT_EQ(master.WriteMultipleWideFloats(kUnit, 7001, core::Span<const float>()).status(), Status::kInvalidArgument);
}

TYPED_TEST(WideRegisters, AnAddressAddedBothWaysIsWide) {
  typename TypeParam::Slave slave(kUnit);
  slave.AddHoldingRegisters({100, 2});
  slave.AddWideHoldingRegisters({100, 1});
  slave.SetHoldingRegister(100, 1);
  slave.SetWideHoldingRegister(100, 2);
  EXPECT_EQ(slave.ProcessPdu(Bytes{0x03, 0x00, 0x64, 0x00, 0x01}), (Bytes{0x03, 0x04, 0, 0, 0, 2}));
  EXPECT_EQ(slave.ProcessPdu(Bytes{0x03, 0x00, 0x65, 0x00, 0x01}), (Bytes{0x03, 0x02, 0, 0}));
}
