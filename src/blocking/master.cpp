#include <array>
#include <cstdint>
#include <string>
#include <tuple>
#include <utility>
#include <vector>
#include "super_modbus/blocking/byte_helpers.hpp"
#include "super_modbus/blocking/master.hpp"
#include "blocking_io.hpp"

namespace supermb {

namespace {

using core::Reply;
using core::Request;
using core::Status;

std::vector<uint16_t> ToVector(const core::RegisterView &registers) {
  std::vector<uint16_t> values(registers.size());
  for (size_t i = 0; i < values.size(); ++i) {
    values[i] = registers[i];
  }
  return values;
}

std::vector<uint8_t> ToVector(core::ByteView bytes) {
  return {bytes.begin(), bytes.end()};
}

Result<std::vector<uint16_t>> Registers(const Reply &reply) {
  if (reply.status != Status::kOk) {
    return {reply.status, reply.exception};
  }
  return ToVector(reply.Registers());
}

Result<std::vector<uint32_t>> WideRegisters(const Reply &reply, WordOrder word_order) {
  if (reply.status != Status::kOk) {
    return {reply.status, reply.exception};
  }
  const core::WideRegisterView registers = reply.WideRegisters();
  std::vector<uint32_t> values(registers.size());
  for (uint16_t i = 0; i < registers.size(); ++i) {
    values[i] = registers.Get(i, word_order);
  }
  return values;
}

Result<std::vector<bool>> Bits(const Reply &reply) {
  if (reply.status != Status::kOk) {
    return {reply.status, reply.exception};
  }
  const core::BitView bits = reply.Bits();
  std::vector<bool> values(bits.size());
  for (size_t i = 0; i < bits.size(); ++i) {
    values[i] = bits[i];
  }
  return values;
}

Result<std::vector<uint8_t>> Data(const Reply &reply) {
  if (reply.status != Status::kOk) {
    return {reply.status, reply.exception};
  }
  return ToVector(reply.Data());
}

Result<void> Done(const Reply &reply) {
  return {reply.status, reply.exception};
}

}  // namespace

Reply MasterBase::Run(const Request &request) {
  for (unsigned attempt = 0;; ++attempt) {
    const Reply reply = Exchange(request, timeout_ms_);
    // Only failures that a repeat can cure: an exception is the device's answer, and a failed transport stays failed
    const bool lost = reply.status == Status::kTimeout || reply.status == Status::kFramingError;
    if (!lost || attempt >= retries_) {
      return reply;
    }
  }
}

Result<std::vector<uint8_t>> MasterBase::Execute(const Request &request) {
  const Reply reply = Run(request);
  if (reply.status != Status::kOk) {
    return {reply.status, reply.exception};
  }
  return ToVector(reply.pdu);
}

Result<std::vector<uint16_t>> MasterBase::ReadHoldingRegisters(uint8_t unit_id, uint16_t start_address,
                                                               uint16_t count) {
  return Registers(Run(Request::ReadHoldingRegisters(unit_id, start_address, count)));
}

Result<std::vector<uint16_t>> MasterBase::ReadInputRegisters(uint8_t unit_id, uint16_t start_address, uint16_t count) {
  return Registers(Run(Request::ReadInputRegisters(unit_id, start_address, count)));
}

Result<std::vector<bool>> MasterBase::ReadCoils(uint8_t unit_id, uint16_t start_address, uint16_t count) {
  return Bits(Run(Request::ReadCoils(unit_id, start_address, count)));
}

Result<std::vector<bool>> MasterBase::ReadDiscreteInputs(uint8_t unit_id, uint16_t start_address, uint16_t count) {
  return Bits(Run(Request::ReadDiscreteInputs(unit_id, start_address, count)));
}

Result<void> MasterBase::WriteSingleRegister(uint8_t unit_id, uint16_t address, uint16_t value) {
  return Done(Run(Request::WriteSingleRegister(unit_id, address, value)));
}

Result<void> MasterBase::WriteSingleCoil(uint8_t unit_id, uint16_t address, bool value) {
  return Done(Run(Request::WriteSingleCoil(unit_id, address, value)));
}

Result<void> MasterBase::WriteMultipleRegisters(uint8_t unit_id, uint16_t start_address,
                                                core::Span<const uint16_t> values) {
  return Done(Run(Request::WriteMultipleRegisters(unit_id, start_address, values)));
}

Result<void> MasterBase::WriteMultipleCoils(uint8_t unit_id, uint16_t start_address, core::Span<const bool> values) {
  return Done(Run(Request::WriteMultipleCoils(unit_id, start_address, values)));
}

Result<void> MasterBase::MaskWriteRegister(uint8_t unit_id, uint16_t address, uint16_t and_mask, uint16_t or_mask) {
  return Done(Run(Request::MaskWriteRegister(unit_id, address, and_mask, or_mask)));
}

Result<std::vector<uint16_t>> MasterBase::ReadWriteMultipleRegisters(uint8_t unit_id, uint16_t read_start,
                                                                     uint16_t read_count, uint16_t write_start,
                                                                     core::Span<const uint16_t> write_values) {
  return Registers(Run(Request::ReadWriteRegisters(unit_id, read_start, read_count, write_start, write_values)));
}

Result<std::vector<uint16_t>> MasterBase::ReadFIFOQueue(uint8_t unit_id, uint16_t fifo_address) {
  return Registers(Run(Request::ReadFifoQueue(unit_id, fifo_address)));
}

bool MasterBase::IsInFloatRange(uint16_t start_address, size_t register_count) const {
  if (!options_.float_range.has_value()) {
    return true;
  }
  const auto [range_start, range_count] = *options_.float_range;
  return start_address >= range_start && start_address + register_count <= size_t{range_start} + range_count;
}

Result<std::vector<float>> MasterBase::ReadFloats(uint8_t unit_id, uint16_t start_address, uint16_t count) {
  const auto semantics = options_.float_count_semantics.value_or(FloatCountSemantics::CountIsFloatCount);
  const size_t num_floats = semantics == FloatCountSemantics::CountIsFloatCount ? count : count / 2;
  const size_t num_registers = semantics == FloatCountSemantics::CountIsFloatCount ? size_t{count} * 2 : count;
  if (num_floats == 0 || num_registers > core::kMaxReadRegisters || !IsInFloatRange(start_address, num_registers)) {
    return core::Status::kInvalidArgument;
  }
  const auto registers = ReadHoldingRegisters(unit_id, start_address, static_cast<uint16_t>(num_registers));
  if (!registers) {
    return {registers.status(), registers.exception()};
  }
  std::vector<float> values(num_floats);
  for (size_t i = 0; i < num_floats; ++i) {
    uint8_t bytes[4];
    EncodeU16((*registers)[2 * i], ByteOrder::BigEndian, bytes);
    EncodeU16((*registers)[2 * i + 1], ByteOrder::BigEndian, bytes + 2);
    values[i] = DecodeFloat(bytes, ByteOrder::BigEndian, options_.word_order);
  }
  return values;
}

Result<void> MasterBase::WriteFloats(uint8_t unit_id, uint16_t start_address, core::Span<const float> values) {
  if (values.empty()) {
    return {};
  }
  if (!IsInFloatRange(start_address, values.size() * 2)) {
    return core::Status::kInvalidArgument;
  }
  std::vector<uint16_t> registers;
  registers.reserve(values.size() * 2);
  for (float value : values) {
    uint8_t bytes[4];
    EncodeFloat(value, ByteOrder::BigEndian, options_.word_order, bytes);
    registers.push_back(DecodeU16(bytes[0], bytes[1], ByteOrder::BigEndian));
    registers.push_back(DecodeU16(bytes[2], bytes[3], ByteOrder::BigEndian));
  }
  return WriteMultipleRegisters(unit_id, start_address, registers);
}

Result<std::vector<uint32_t>> MasterBase::ReadWideHoldingRegisters(uint8_t unit_id, uint16_t start_address,
                                                                   uint16_t count) {
  return WideRegisters(Run(Request::ReadWideHoldingRegisters(unit_id, start_address, count)), options_.word_order);
}

Result<std::vector<uint32_t>> MasterBase::ReadWideInputRegisters(uint8_t unit_id, uint16_t start_address,
                                                                 uint16_t count) {
  return WideRegisters(Run(Request::ReadWideInputRegisters(unit_id, start_address, count)), options_.word_order);
}

Result<void> MasterBase::WriteSingleWideRegister(uint8_t unit_id, uint16_t address, uint32_t value) {
  return Done(Run(Request::WriteSingleWideRegister(unit_id, address, value, options_.word_order)));
}

Result<void> MasterBase::WriteMultipleWideRegisters(uint8_t unit_id, uint16_t start_address,
                                                    core::Span<const uint32_t> values) {
  return Done(Run(Request::WriteMultipleWideRegisters(unit_id, start_address, values, options_.word_order)));
}

Result<std::vector<float>> MasterBase::ReadWideFloats(uint8_t unit_id, uint16_t start_address, uint16_t count) {
  const auto registers = ReadWideHoldingRegisters(unit_id, start_address, count);
  if (!registers) {
    return {registers.status(), registers.exception()};
  }
  std::vector<float> values(registers->size());
  for (size_t i = 0; i < values.size(); ++i) {
    values[i] = core::BitsToFloat((*registers)[i]);
  }
  return values;
}

Result<void> MasterBase::WriteSingleWideFloat(uint8_t unit_id, uint16_t address, float value) {
  return WriteSingleWideRegister(unit_id, address, core::FloatToBits(value));
}

Result<void> MasterBase::WriteMultipleWideFloats(uint8_t unit_id, uint16_t start_address,
                                                 core::Span<const float> values) {
  std::vector<uint32_t> registers(values.size());
  for (size_t i = 0; i < registers.size(); ++i) {
    registers[i] = core::FloatToBits(values[i]);
  }
  return WriteMultipleWideRegisters(unit_id, start_address, registers);
}

Result<uint8_t> MasterBase::ReadExceptionStatus(uint8_t unit_id) {
  const Reply reply = Run(Request::ReadExceptionStatus(unit_id));
  if (reply.status != Status::kOk) {
    return {reply.status, reply.exception};
  }
  return reply.ExceptionStatus();
}

Result<std::vector<uint8_t>> MasterBase::Diagnostics(uint8_t unit_id, uint16_t sub_function_code,
                                                     core::Span<const uint8_t> data) {
  return Data(Run(Request::Diagnostics(unit_id, sub_function_code, data)));
}

Result<std::pair<uint8_t, uint16_t>> MasterBase::GetComEventCounter(uint8_t unit_id) {
  const Reply reply = Run(Request::GetCommEventCounter(unit_id));
  uint16_t status = 0;
  uint16_t count = 0;
  if (reply.status != Status::kOk) {
    return {reply.status, reply.exception};
  }
  if (!reply.EventCounter(status, count)) {
    return Status::kMalformedResponse;
  }
  return std::make_pair(static_cast<uint8_t>(status == 0xFFFF ? 0xFF : 0x00), count);
}

Result<std::vector<uint8_t>> MasterBase::GetComEventLog(uint8_t unit_id) {
  constexpr size_t kHeaderSize = 6;  // status, event count, message count
  const Reply reply = Run(Request::GetCommEventLog(unit_id));
  if (reply.status == Status::kOk && reply.Data().size() < kHeaderSize) {
    return Status::kMalformedResponse;
  }
  return Data(reply);
}

Result<std::vector<uint8_t>> MasterBase::ReportSlaveID(uint8_t unit_id) {
  return Data(Run(Request::ReportServerId(unit_id)));
}

Result<DeviceIdentification> MasterBase::ReadDeviceIdentification(uint8_t unit_id, core::DeviceIdCode code) {
  if (code == core::DeviceIdCode::kIndividual) {
    return Status::kInvalidArgument;  // that is ReadDeviceIdentificationObject()
  }
  DeviceIdentification result;
  uint8_t start = 0;
  for (;;) {
    const Reply reply = Run(Request::ReadDeviceIdentification(unit_id, code, start));
    if (reply.status != Status::kOk) {
      return {reply.status, reply.exception};
    }
    core::DeviceId id = reply.DeviceId();
    result.conformity_level = id.conformity & 0x7FU;
    result.individual_access = (id.conformity & 0x80U) != 0;
    uint8_t object_id = 0;
    core::ByteView value;
    while (id.Next(object_id, value)) {
      result.objects[object_id].assign(value.begin(), value.end());
    }
    if (!id.more_follows) {
      return result;
    }
    // Each response has to go on after the one before, or a confused device could keep this going for ever
    if (id.next_object_id <= start) {
      return Status::kMalformedResponse;
    }
    start = id.next_object_id;
  }
}

Result<std::string> MasterBase::ReadDeviceIdentificationObject(uint8_t unit_id, uint8_t object_id) {
  const Reply reply = Run(Request::ReadDeviceIdentification(unit_id, core::DeviceIdCode::kIndividual, object_id));
  if (reply.status != Status::kOk) {
    return {reply.status, reply.exception};
  }
  core::DeviceId id = reply.DeviceId();
  uint8_t received = 0;
  core::ByteView value;
  if (!id.Next(received, value) || received != object_id) {
    return Status::kMalformedResponse;
  }
  return std::string(value.begin(), value.end());
}

Result<FileRecordMap> MasterBase::ReadFileRecord(
    uint8_t unit_id, core::Span<const std::tuple<uint16_t, uint16_t, uint16_t>> file_records) {
  std::vector<core::FileRecordRef> records;
  records.reserve(file_records.size());
  for (const auto &[file, record, length] : file_records) {
    records.push_back({file, record, length});
  }
  const Reply reply = Run(Request::ReadFileRecords(unit_id, core::Span<const core::FileRecordRef>(records)));
  if (reply.status != Status::kOk) {
    return {reply.status, reply.exception};
  }
  core::ByteView data = reply.Data();
  FileRecordMap result;
  for (const auto &record : records) {
    core::RegisterView registers;
    if (core::NextFileRecord(data, record.length, options_.byte_order, registers) != Status::kOk) {
      return Status::kMalformedResponse;
    }
    result[{record.file, record.record}] = ToVector(registers);
  }
  if (!data.empty()) {
    return Status::kMalformedResponse;  // more than was asked for
  }
  return result;
}

Result<void> MasterBase::WriteFileRecord(
    uint8_t unit_id, core::Span<const std::tuple<uint16_t, uint16_t, std::vector<uint16_t>>> file_records) {
  std::array<uint8_t, core::kMaxPduSize> pdu;
  size_t size = 0;
  for (const auto &[file, record, values] : file_records) {
    size = core::AppendWriteFileRecord(file, record, values, options_.byte_order, pdu, size);
    if (size == 0) {
      break;
    }
  }
  // An empty PDU, for records that do not fit in a request, is refused as an invalid argument
  return Done(Run(Request::Pdu(unit_id, core::ByteView(pdu.data(), size), core::ReplyKind::kEcho)));
}

template <typename Framing>
Reply BasicMaster<Framing>::Exchange(const Request &request, uint32_t timeout_ms) {
  return detail::Exchange(client_, transport_, request, timeout_ms);
}

template class BasicMaster<core::RtuFraming>;
template class BasicMaster<core::AsciiFraming>;
template class BasicMaster<core::MbapFraming>;

}  // namespace supermb
