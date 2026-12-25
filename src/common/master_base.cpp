#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <tuple>
#include <utility>
#include <vector>
#include "common/byte_helpers.hpp"
#include "common/master_base.hpp"

namespace supermb {

namespace {

using PduBuffer = std::array<uint8_t, core::kMaxPduSize>;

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

core::ByteView Pdu(const PduBuffer &buffer, size_t size) {
  return {buffer.data(), size};
}

}  // namespace

core::Status MasterBase::Transact(uint8_t unit_id, core::ByteView request, core::ByteView &response) {
  return Transact(unit_id, request, response, timeout_ms_);
}

core::Status MasterBase::Transact(uint8_t unit_id, core::ByteView request, core::ByteView &response,
                                  uint32_t timeout_ms) {
  last_exception_ = ExceptionCode::kNone;
  if (request.empty()) {  // builders return size 0 for arguments the protocol does not allow
    last_status_ = core::Status::kInvalidArgument;
    return last_status_;
  }
  for (unsigned attempt = 0;; ++attempt) {
    last_status_ = Exchange(unit_id, request, response, last_exception_, timeout_ms);
    // Only failures that a repeat can cure: an exception is the device's answer, and a failed transport stays failed
    const bool lost = last_status_ == core::Status::kTimeout || last_status_ == core::Status::kFramingError;
    if (!lost || attempt >= retries_) {
      return last_status_;
    }
  }
}

bool MasterBase::Finish(core::Status status) {
  last_status_ = status;
  return status == core::Status::kOk;
}

std::optional<std::vector<uint16_t>> MasterBase::ReadRegisters(FunctionCode function_code, uint8_t unit_id,
                                                               uint16_t start_address, uint16_t count) {
  PduBuffer request;
  const size_t size = core::BuildReadRequest(function_code, start_address, count, options_.byte_order, request);
  core::ByteView response;
  core::RegisterView registers;
  if (Transact(unit_id, Pdu(request, size), response) != core::Status::kOk ||
      !Finish(core::ParseRegisters(response, count, options_.byte_order, registers))) {
    return {};
  }
  return ToVector(registers);
}

std::optional<std::vector<bool>> MasterBase::ReadBits(FunctionCode function_code, uint8_t unit_id,
                                                      uint16_t start_address, uint16_t count) {
  PduBuffer request;
  const size_t size = core::BuildReadRequest(function_code, start_address, count, options_.byte_order, request);
  core::ByteView response;
  core::BitView bits;
  if (Transact(unit_id, Pdu(request, size), response) != core::Status::kOk ||
      !Finish(core::ParseBits(response, count, bits))) {
    return {};
  }
  std::vector<bool> values(count);
  for (size_t i = 0; i < count; ++i) {
    values[i] = bits[i];
  }
  return values;
}

bool MasterBase::Write(uint8_t unit_id, core::ByteView request) {
  core::ByteView response;
  if (Transact(unit_id, request, response) != core::Status::kOk) {
    return false;
  }
  return response.empty() || Finish(core::ParseWriteEcho(response, request));  // broadcasts are not answered
}

std::optional<std::vector<uint16_t>> MasterBase::ReadHoldingRegisters(uint8_t unit_id, uint16_t start_address,
                                                                      uint16_t count) {
  return ReadRegisters(FunctionCode::kReadHR, unit_id, start_address, count);
}

std::optional<std::vector<uint16_t>> MasterBase::ReadInputRegisters(uint8_t unit_id, uint16_t start_address,
                                                                    uint16_t count) {
  return ReadRegisters(FunctionCode::kReadIR, unit_id, start_address, count);
}

std::optional<std::vector<bool>> MasterBase::ReadCoils(uint8_t unit_id, uint16_t start_address, uint16_t count) {
  return ReadBits(FunctionCode::kReadCoils, unit_id, start_address, count);
}

std::optional<std::vector<bool>> MasterBase::ReadDiscreteInputs(uint8_t unit_id, uint16_t start_address,
                                                                uint16_t count) {
  return ReadBits(FunctionCode::kReadDI, unit_id, start_address, count);
}

bool MasterBase::IsInFloatRange(uint16_t start_address, size_t register_count) const {
  if (!options_.float_range.has_value()) {
    return true;
  }
  const auto [range_start, range_count] = *options_.float_range;
  return start_address >= range_start && start_address + register_count <= size_t{range_start} + range_count;
}

std::optional<std::vector<float>> MasterBase::ReadFloats(uint8_t unit_id, uint16_t start_address, uint16_t count) {
  const auto semantics = options_.float_count_semantics.value_or(FloatCountSemantics::CountIsFloatCount);
  const size_t num_floats = semantics == FloatCountSemantics::CountIsFloatCount ? count : count / 2;
  const size_t num_registers = semantics == FloatCountSemantics::CountIsFloatCount ? size_t{count} * 2 : count;
  if (num_floats == 0 || num_registers > core::kMaxReadRegisters || !IsInFloatRange(start_address, num_registers)) {
    Finish(core::Status::kInvalidArgument);
    return {};
  }
  const auto registers = ReadHoldingRegisters(unit_id, start_address, static_cast<uint16_t>(num_registers));
  if (!registers.has_value()) {
    return {};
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

bool MasterBase::WriteFloats(uint8_t unit_id, uint16_t start_address, std::span<const float> values) {
  if (values.empty()) {
    return true;
  }
  if (!IsInFloatRange(start_address, values.size() * 2)) {
    return Finish(core::Status::kInvalidArgument);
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

bool MasterBase::WriteSingleRegister(uint8_t unit_id, uint16_t address, uint16_t value) {
  PduBuffer pdu;
  return Write(unit_id, Pdu(pdu, core::BuildWriteSingleRegister(address, value, options_.byte_order, pdu)));
}

bool MasterBase::WriteSingleCoil(uint8_t unit_id, uint16_t address, bool value) {
  PduBuffer pdu;
  return Write(unit_id, Pdu(pdu, core::BuildWriteSingleCoil(address, value, options_.byte_order, pdu)));
}

bool MasterBase::WriteMultipleRegisters(uint8_t unit_id, uint16_t start_address, std::span<const uint16_t> values) {
  PduBuffer pdu;
  return Write(unit_id, Pdu(pdu, core::BuildWriteMultipleRegisters(start_address, values, options_.byte_order, pdu)));
}

bool MasterBase::WriteMultipleCoils(uint8_t unit_id, uint16_t start_address, std::span<const bool> values) {
  PduBuffer pdu;
  return Write(unit_id, Pdu(pdu, core::BuildWriteMultipleCoils(start_address, values, options_.byte_order, pdu)));
}

bool MasterBase::MaskWriteRegister(uint8_t unit_id, uint16_t address, uint16_t and_mask, uint16_t or_mask) {
  PduBuffer pdu;
  return Write(unit_id, Pdu(pdu, core::BuildMaskWriteRegister(address, and_mask, or_mask, options_.byte_order, pdu)));
}

std::optional<uint8_t> MasterBase::ReadExceptionStatus(uint8_t unit_id) {
  PduBuffer request;
  const size_t size = core::BuildSimpleRequest(FunctionCode::kReadExceptionStatus, request);
  core::ByteView response;
  if (Transact(unit_id, Pdu(request, size), response) != core::Status::kOk ||
      !Finish(response.size() == 2 ? core::Status::kOk : core::Status::kMalformedResponse)) {
    return {};
  }
  return response[1];
}

std::optional<std::vector<uint8_t>> MasterBase::Diagnostics(uint8_t unit_id, uint16_t sub_function_code,
                                                            std::span<const uint8_t> data) {
  PduBuffer request;
  const size_t size = core::BuildDiagnostics(sub_function_code, data, options_.byte_order, request);
  core::ByteView response;
  // The response repeats the sub-function; what follows depends on it
  if (Transact(unit_id, Pdu(request, size), response) != core::Status::kOk ||
      !Finish(response.size() >= 3 && response[1] == request[1] && response[2] == request[2]
                  ? core::Status::kOk
                  : core::Status::kMalformedResponse)) {
    return {};
  }
  return ToVector(response.Skip(1));
}

std::optional<std::pair<uint8_t, uint16_t>> MasterBase::GetComEventCounter(uint8_t unit_id) {
  PduBuffer request;
  const size_t size = core::BuildSimpleRequest(FunctionCode::kGetComEventCounter, request);
  core::ByteView response;
  uint16_t status = 0;
  uint16_t count = 0;
  if (Transact(unit_id, Pdu(request, size), response) != core::Status::kOk ||
      !Finish(core::ParseEventCounter(response, options_.byte_order, status, count))) {
    return {};
  }
  return std::make_pair(static_cast<uint8_t>(status == 0xFFFF ? 0xFF : 0x00), count);
}

std::optional<std::vector<uint8_t>> MasterBase::GetComEventLog(uint8_t unit_id) {
  PduBuffer request;
  const size_t size = core::BuildSimpleRequest(FunctionCode::kGetComEventLog, request);
  core::ByteView response;
  core::ByteView data;
  constexpr size_t kHeaderSize = 6;  // status, event count, message count
  if (Transact(unit_id, Pdu(request, size), response) != core::Status::kOk ||
      !Finish(core::ParseCounted(response, data)) ||
      !Finish(data.size() >= kHeaderSize ? core::Status::kOk : core::Status::kMalformedResponse)) {
    return {};
  }
  return ToVector(data);
}

std::optional<std::vector<uint8_t>> MasterBase::ReportSlaveID(uint8_t unit_id) {
  PduBuffer request;
  const size_t size = core::BuildSimpleRequest(FunctionCode::kReportSlaveID, request);
  core::ByteView response;
  core::ByteView data;
  if (Transact(unit_id, Pdu(request, size), response) != core::Status::kOk ||
      !Finish(core::ParseCounted(response, data))) {
    return {};
  }
  return ToVector(data);
}

std::optional<std::vector<uint16_t>> MasterBase::ReadWriteMultipleRegisters(uint8_t unit_id, uint16_t read_start,
                                                                            uint16_t read_count, uint16_t write_start,
                                                                            std::span<const uint16_t> write_values) {
  PduBuffer request;
  const size_t size =
      core::BuildReadWriteRegisters(read_start, read_count, write_start, write_values, options_.byte_order, request);
  core::ByteView response;
  core::RegisterView registers;
  if (Transact(unit_id, Pdu(request, size), response) != core::Status::kOk ||
      !Finish(core::ParseRegisters(response, read_count, options_.byte_order, registers))) {
    return {};
  }
  return ToVector(registers);
}

std::optional<std::vector<uint16_t>> MasterBase::ReadFIFOQueue(uint8_t unit_id, uint16_t fifo_address) {
  PduBuffer request;
  const size_t size = core::BuildReadFifo(fifo_address, options_.byte_order, request);
  core::ByteView response;
  core::RegisterView registers;
  if (Transact(unit_id, Pdu(request, size), response) != core::Status::kOk ||
      !Finish(core::ParseFifo(response, options_.byte_order, registers))) {
    return {};
  }
  return ToVector(registers);
}

std::optional<FileRecordMap> MasterBase::ReadFileRecord(
    uint8_t unit_id, std::span<const std::tuple<uint16_t, uint16_t, uint16_t>> file_records) {
  std::vector<core::FileRecordRef> records;
  records.reserve(file_records.size());
  for (const auto &[file, record, length] : file_records) {
    records.push_back({file, record, length});
  }
  PduBuffer request;
  const size_t size = core::BuildReadFileRecords(records, options_.byte_order, request);
  core::ByteView response;
  core::ByteView data;
  if (Transact(unit_id, Pdu(request, size), response) != core::Status::kOk ||
      !Finish(core::ParseCounted(response, data))) {
    return {};
  }
  FileRecordMap result;
  for (const auto &record : records) {
    core::RegisterView registers;
    if (!Finish(core::NextFileRecord(data, record.length, options_.byte_order, registers))) {
      return {};
    }
    result[{record.file, record.record}] = ToVector(registers);
  }
  if (!Finish(data.empty() ? core::Status::kOk : core::Status::kMalformedResponse)) {
    return {};  // more than was asked for
  }
  return result;
}

bool MasterBase::WriteFileRecord(uint8_t unit_id,
                                 std::span<const std::tuple<uint16_t, uint16_t, std::vector<uint16_t>>> file_records) {
  PduBuffer request;
  size_t size = 0;
  for (const auto &[file, record, values] : file_records) {
    size = core::AppendWriteFileRecord(file, record, values, options_.byte_order, request, size);
    if (size == 0) {
      break;
    }
  }
  return Write(unit_id, Pdu(request, size));
}

}  // namespace supermb
