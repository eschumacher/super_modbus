/**
 * @file example_enron.cpp
 * @brief Registers of 32 bits at one address, as flow computers have them (Enron or Daniel Modbus)
 *
 * In standard Modbus a register has 16 bits and a float takes two of them. Enron laid its flow computers out in
 * another way: 3001 to 3999 are registers of 16 bits, 5001 to 5999 are integers and 7001 to 7999 are floats of 32
 * bits, each at one address. A request for two of them asks for a quantity of 2 and gets eight bytes. The library
 * calls these wide registers, and any address can be one.
 *
 * A slave and a master in one program, joined by a transport that hands what one writes to the other.
 */

#include <algorithm>
#include <cstdint>
#include <iostream>
#include <vector>
#include "super_modbus/super_modbus.hpp"

namespace {

/** @brief Hands every request to the slave at once and keeps its reply for the master. */
class Loopback final : public supermb::PollingTransport {
 public:
  explicit Loopback(supermb::RtuSlave &slave)
      : slave_(slave) {}

  int Write(supermb::core::ByteView request) override {
    line_.ClearWriteBuffer();
    line_.SetReadData(request);
    line_.ResetReadPosition();
    slave_.Poll(line_);
    const auto reply = line_.GetWrittenData();
    reply_.assign(reply.begin(), reply.end());
    return static_cast<int>(request.size());
  }
  bool Flush() override { return true; }
  int ReadAvailable(supermb::core::ByteSpan buffer) override {
    const size_t count = std::min(buffer.size(), reply_.size());
    std::copy_n(reply_.begin(), count, buffer.begin());
    reply_.erase(reply_.begin(), reply_.begin() + static_cast<std::ptrdiff_t>(count));
    return static_cast<int>(count);
  }

 private:
  supermb::RtuSlave &slave_;
  supermb::MemoryTransport line_;
  std::vector<uint8_t> reply_;
};

}  // namespace

int main() {
  // The flow computer
  supermb::RtuSlave slave(1);
  slave.AddHoldingRegisters({3001, 10});
  slave.AddWideHoldingRegisters({5001, 10});
  slave.AddWideHoldingRegisters({7001, 10});
  slave.SetWideHoldingRegister(5001, 1234567);  // a counter
  slave.SetWideHoldingFloat(7001, 101.325F);    // a pressure
  slave.SetWideHoldingFloat(7002, 15.5F);       // a temperature

  // The host that polls it
  Loopback transport(slave);
  supermb::RtuMaster master(transport);

  const auto counters = master.ReadWideHoldingRegisters(1, 5001, 1);
  const auto floats = master.ReadWideFloats(1, 7001, 2);  // two values: quantity 2, eight bytes
  if (!counters || !floats) {
    std::cerr << "reading failed\n";
    return 1;
  }
  std::cout << "5001: " << counters->front() << "\n7001: " << floats->at(0) << "\n7002: " << floats->at(1) << "\n";

  const bool done = master.WriteSingleWideFloat(1, 7003, 2000.0F).ok();
  const auto written = slave.GetWideHoldingFloat(7003);
  if (!done || !written) {
    std::cerr << "writing failed\n";
    return 1;
  }
  std::cout << "7003 written: " << *written << "\n";
  return 0;
}
