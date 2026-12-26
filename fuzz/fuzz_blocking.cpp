// libFuzzer target: the blocking masters and slaves, fed arbitrary bytes through a transport.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <tuple>
#include <vector>
#include "super_modbus/super_modbus.hpp"

namespace {

using supermb::core::Request;
using supermb::core::Status;

void Check(bool condition) {
  if (!condition) {
    std::abort();
  }
}

/** @brief Hands out the fuzz input in pieces and never waits: when the input is used up, the connection is closed. */
class FuzzTransport : public supermb::ByteTransport {
 public:
  FuzzTransport(const uint8_t *data, size_t size, size_t chunk)
      : data_(data),
        size_(size),
        chunk_(chunk) {}

  int Read(supermb::core::ByteSpan buffer, uint32_t /*timeout_ms*/) override {
    const size_t count = std::min({buffer.size(), size_, chunk_});
    if (count == 0) {
      return -1;
    }
    std::copy_n(data_, count, buffer.begin());
    data_ += count;
    size_ -= count;
    return static_cast<int>(count);
  }
  int Write(supermb::core::ByteView data) override {
    Check(data.size() <= supermb::core::AsciiFraming::kMaxAduSize);
    return static_cast<int>(data.size());
  }
  bool Empty() const { return size_ == 0; }

 private:
  const uint8_t *data_;
  size_t size_;
  size_t chunk_;
};

template <typename SlaveT>
void Serve(FuzzTransport &transport, const supermb::WireFormatOptions &options, bool any_unit, bool poll) {
  SlaveT slave(1, options);
  slave.AddHoldingRegisters({0, 130});
  slave.AddInputRegisters({0, 130});
  slave.AddCoils({0, 64});
  slave.AddDiscreteInputs({0, 64});
  slave.AddFloatRange(1000, 8);
  slave.SetFIFOQueue(0, {1, 2, 3});
  slave.SetFIFOQueue(1, std::vector<uint16_t>(40, 9));
  slave.SetDeviceIdentification(0, "vendor");
  slave.SetDeviceIdentification(1, "");
  slave.SetDeviceIdentification(2, std::string(244, 'r'));
  slave.SetDeviceIdentification(5, std::string(130, 'm'));
  slave.SetDeviceIdentification(0x80, std::string(200, 'o'));
  slave.SetAcceptAnyUnitId(any_unit);
  while (!transport.Empty()) {
    if (poll) {
      (void)slave.Poll(transport, 5);
    } else {
      (void)slave.ProcessIncomingFrame(transport, 1000);
    }
  }
}

template <typename MasterT>
void Ask(FuzzTransport &transport, const supermb::WireFormatOptions &options, uint8_t retries) {
  MasterT master(transport, options);
  master.SetRetries(retries);
  const std::array<uint16_t, 3> registers{1, 2, 3};
  const std::array<bool, 5> bits{true, false, true, true, false};
  const std::array<uint8_t, 2> echo{0xA5, 0x37};
  const std::vector<std::tuple<uint16_t, uint16_t, uint16_t>> wanted{{4, 1, 2}, {3, 9, 1}};
  const std::vector<std::tuple<uint16_t, uint16_t, std::vector<uint16_t>>> records{{4, 7, {1, 2, 3}}};
  const std::array<uint8_t, 3> custom{0x41, 0x01, 0x02};

  // Whatever arrives, a call either fails with a reason or returns a value of the shape that was asked for
  if (const auto result = master.ReadHoldingRegisters(1, 0, 10)) {
    Check(result->size() == 10);
  } else {
    Check(result.status() != Status::kOk);
  }
  if (const auto result = master.ReadInputRegisters(1, 5, 125)) {
    Check(result->size() == 125);
  }
  if (const auto result = master.ReadCoils(1, 0, 19)) {
    Check(result->size() == 19);
  }
  if (const auto result = master.ReadDiscreteInputs(1, 0, 2000)) {
    Check(result->size() == 2000);
  }
  (void)master.WriteSingleRegister(1, 1, 3);
  (void)master.WriteSingleCoil(1, 2, true);
  (void)master.WriteMultipleRegisters(1, 1, registers);
  (void)master.WriteMultipleCoils(1, 1, bits);
  (void)master.MaskWriteRegister(1, 4, 0x00F2, 0x0025);
  if (const auto result = master.ReadWriteMultipleRegisters(1, 3, 6, 14, registers)) {
    Check(result->size() == 6);
  }
  if (const auto result = master.ReadFloats(1, 0, 4)) {
    Check(result->size() == 4);
  }
  if (const auto result = master.ReadFIFOQueue(1, 0)) {
    Check(result->size() <= 31);
  }
  (void)master.ReadExceptionStatus(1);
  (void)master.Diagnostics(1, 0, echo);
  (void)master.GetComEventCounter(1);
  if (const auto result = master.GetComEventLog(1)) {
    Check(result->size() >= 6);
  }
  (void)master.ReportSlaveID(1);
  if (const auto result = master.ReadDeviceIdentification(1, supermb::core::DeviceIdCode::kExtended)) {
    Check(result->conformity_level <= 0x7F);
  }
  (void)master.ReadDeviceIdentificationObject(1, 2);
  if (const auto result = master.ReadFileRecord(1, wanted)) {
    Check(result->size() == 2);
  }
  (void)master.WriteFileRecord(1, records);
  if (const auto result = master.Execute(Request::Pdu(1, custom))) {
    Check(!result->empty() && (*result)[0] == 0x41);
  }
  (void)master.WriteSingleRegister(0, 1, 3);  // a broadcast on serial lines
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  if (size < 2) {
    return 0;
  }
  const uint8_t mode = data[0];
  const size_t chunk = data[1] == 0 ? 1000 : data[1];
  FuzzTransport transport(data + 2, size - 2, chunk);
  supermb::WireFormatOptions options;
  options.byte_order = (mode & 0x08) != 0 ? supermb::ByteOrder::LittleEndian : supermb::ByteOrder::BigEndian;
  options.word_order = (mode & 0x10) != 0 ? supermb::WordOrder::LowWordFirst : supermb::WordOrder::HighWordFirst;
  const bool flag = (mode & 0x20) != 0;
  const bool poll = (mode & 0x40) != 0;
  switch (mode & 0x07) {
    case 0:
      Serve<supermb::RtuSlave>(transport, options, flag, poll);
      break;
    case 1:
      Serve<supermb::AsciiSlave>(transport, options, flag, poll);
      break;
    case 2:
      Serve<supermb::TcpSlave>(transport, options, flag, poll);
      break;
    case 3:
      Ask<supermb::RtuMaster>(transport, options, flag ? 1 : 0);
      break;
    case 4:
      Ask<supermb::AsciiMaster>(transport, options, flag ? 1 : 0);
      break;
    case 5:
      Ask<supermb::TcpMaster>(transport, options, flag ? 1 : 0);
      break;
    default: {
      // A request PDU straight into the slave: the response is a PDU too
      supermb::RtuSlave slave(1, options);
      slave.AddHoldingRegisters({0, 130});
      slave.AddCoils({0, 64});
      slave.AddFloatRange(100, 8);
      const std::vector<uint8_t> response = slave.ProcessPdu(supermb::core::ByteView(data + 2, size - 2));
      Check(response.size() <= supermb::core::kMaxPduSize);
      break;
    }
  }
  return 0;
}
