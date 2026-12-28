#include <algorithm>
#include <cstdint>
#include <optional>
#include <vector>
#include "super_modbus/blocking/byte_helpers.hpp"
#include "super_modbus/blocking/register_bank.hpp"

namespace supermb {

namespace {

template <typename Value, typename View>
ExceptionCode ReadAll(const AddressMap<Value> &map, uint16_t address, View &out) {
  for (int i = 0; i < out.size(); ++i) {
    const auto value = map[address + i];
    if (!value.has_value()) {
      return ExceptionCode::kIllegalDataAddress;
    }
    out.Set(i, *value);
  }
  return ExceptionCode::kNone;
}

template <typename Value, typename View>
ExceptionCode WriteAll(AddressMap<Value> &map, uint16_t address, const View &values) {
  for (int i = 0; i < values.size(); ++i) {
    if (!map[address + i].has_value()) {
      return ExceptionCode::kIllegalDataAddress;
    }
  }
  for (int i = 0; i < values.size(); ++i) {
    map.Set(address + i, static_cast<Value>(values[i]));
  }
  return ExceptionCode::kNone;
}

ExceptionCode ReadAllWide(const AddressMap<uint32_t> &map, uint16_t address, core::MutableWideRegisterView out,
                          WordOrder word_order) {
  for (int i = 0; i < out.size(); ++i) {
    const auto value = map[address + i];
    if (!value.has_value()) {
      return ExceptionCode::kIllegalDataAddress;
    }
    out.Set(i, *value, word_order);
  }
  return ExceptionCode::kNone;
}

constexpr uint32_t FileKey(uint16_t file, uint16_t record) {
  return (static_cast<uint32_t>(file) << 16) | record;
}

}  // namespace

void RegisterBank::AddFloatRange(uint16_t start_register, uint16_t register_count) {
  if (register_count == 0 || (register_count % 2) != 0) {
    return;
  }
  float_start_ = start_register;
  float_registers_.resize(register_count, 0);
}

bool RegisterBank::SetFloat(size_t float_index, float value) {
  if (float_index >= float_registers_.size() / 2) {
    return false;
  }
  uint8_t bytes[4];
  EncodeFloat(value, ByteOrder::BigEndian, word_order_, bytes);
  float_registers_[float_index * 2] = DecodeU16(bytes[0], bytes[1], ByteOrder::BigEndian);
  float_registers_[float_index * 2 + 1] = DecodeU16(bytes[2], bytes[3], ByteOrder::BigEndian);
  return true;
}

ExceptionCode RegisterBank::ReadCoils(uint16_t address, core::MutableBitView out) {
  const Guard guard(*this);
  return ReadAll(coils_, address, out);
}

ExceptionCode RegisterBank::ReadDiscreteInputs(uint16_t address, core::MutableBitView out) {
  const Guard guard(*this);
  return ReadAll(discrete_inputs_, address, out);
}

ExceptionCode RegisterBank::ReadHoldingRegisters(uint16_t address, core::MutableRegisterView out) {
  const Guard guard(*this);
  const size_t float_end = float_start_ + float_registers_.size();
  if (out.size() % 2 == 0 && address >= float_start_ && size_t{address} + out.size() <= float_end) {
    for (size_t i = 0; i < out.size(); ++i) {
      out.Set(i, float_registers_[address - float_start_ + i]);
    }
    return ExceptionCode::kNone;
  }
  return ReadAll(holding_registers_, address, out);
}

ExceptionCode RegisterBank::ReadInputRegisters(uint16_t address, core::MutableRegisterView out) {
  const Guard guard(*this);
  return ReadAll(input_registers_, address, out);
}

ExceptionCode RegisterBank::WriteCoils(uint16_t address, core::BitView values) {
  const Guard guard(*this);
  return WriteAll(coils_, address, values);
}

ExceptionCode RegisterBank::WriteHoldingRegisters(uint16_t address, core::RegisterView values) {
  const Guard guard(*this);
  const size_t end = size_t{address} + values.size();
  const size_t float_end = float_start_ + float_registers_.size();
  if (address < float_end && end > float_start_) {
    // Floats are written whole: no single registers, and nothing straddling the edge of the range
    if (values.size() % 2 != 0 || address < float_start_ || end > float_end) {
      return ExceptionCode::kIllegalDataAddress;
    }
    for (size_t i = 0; i < values.size(); ++i) {
      float_registers_[address - float_start_ + i] = values[i];
    }
    return ExceptionCode::kNone;
  }
  return WriteAll(holding_registers_, address, values);
}

ExceptionCode RegisterBank::ReadWideHoldingRegisters(uint16_t address, core::MutableWideRegisterView out) {
  const Guard guard(*this);
  return ReadAllWide(wide_holding_registers_, address, out, word_order_);
}

ExceptionCode RegisterBank::ReadWideInputRegisters(uint16_t address, core::MutableWideRegisterView out) {
  const Guard guard(*this);
  return ReadAllWide(wide_input_registers_, address, out, word_order_);
}

ExceptionCode RegisterBank::WriteWideHoldingRegisters(uint16_t address, core::WideRegisterView values) {
  const Guard guard(*this);
  for (int i = 0; i < values.size(); ++i) {
    if (!wide_holding_registers_.Has(address + i)) {
      return ExceptionCode::kIllegalDataAddress;
    }
  }
  for (int i = 0; i < values.size(); ++i) {
    wide_holding_registers_.Set(address + i, values.Get(i, word_order_));
  }
  return ExceptionCode::kNone;
}

ExceptionCode RegisterBank::ReadFifo(uint16_t address, core::MutableRegisterView out, uint16_t &count) {
  const Guard guard(*this);
  const auto fifo = fifos_.find(address);
  if (fifo == fifos_.end()) {
    return ExceptionCode::kIllegalDataAddress;
  }
  if (fifo->second.size() > out.size()) {
    return ExceptionCode::kIllegalDataValue;
  }
  count = static_cast<uint16_t>(fifo->second.size());
  for (size_t i = 0; i < count; ++i) {
    out.Set(i, fifo->second[i]);
  }
  return ExceptionCode::kNone;
}

ExceptionCode RegisterBank::ReadFileRecord(uint16_t file, uint16_t record, core::MutableRegisterView out) {
  const Guard guard(*this);
  const auto entry = file_records_.find(FileKey(file, record));
  if (entry == file_records_.end() || entry->second.size() < out.size()) {
    return ExceptionCode::kIllegalDataAddress;
  }
  for (size_t i = 0; i < out.size(); ++i) {
    out.Set(i, entry->second[i]);
  }
  return ExceptionCode::kNone;
}

ExceptionCode RegisterBank::WriteFileRecord(uint16_t file, uint16_t record, core::RegisterView values) {
  const Guard guard(*this);
  std::vector<uint16_t> data(values.size());
  for (size_t i = 0; i < data.size(); ++i) {
    data[i] = values[i];
  }
  file_records_[FileKey(file, record)] = std::move(data);
  return ExceptionCode::kNone;
}

ExceptionCode RegisterBank::ReadExceptionStatus(uint8_t &status) {
  status = 0;
  return ExceptionCode::kNone;
}

ExceptionCode RegisterBank::ReportServerId(core::ByteSpan out, size_t &size) {
  const Guard guard(*this);
  out[0] = server_id_;
  out[1] = 0xFF;  // run indicator: on
  size = 2;
  return ExceptionCode::kNone;
}

bool RegisterBank::SetDeviceIdObject(uint8_t object_id, std::string_view value) {
  if (!core::IsDeviceIdObject(object_id) || value.size() > core::kMaxDeviceIdObjectSize) {
    return false;
  }
  device_id_[object_id] = std::string(value);
  return true;
}

ExceptionCode RegisterBank::ReadDeviceIdObject(uint8_t object_id, core::ByteView &value) {
  const Guard guard(*this);
  if (device_id_.empty()) {
    return ExceptionCode::kIllegalFunction;  // a device that has not been given an identification has none
  }
  const auto found = device_id_.find(object_id);
  if (found == device_id_.end()) {
    return ExceptionCode::kIllegalDataAddress;
  }
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): text as bytes
  value = core::ByteView(reinterpret_cast<const uint8_t *>(found->second.data()), found->second.size());
  return ExceptionCode::kNone;
}

ExceptionCode RegisterBank::Diagnostics(uint16_t /*sub_function*/, core::ByteView data, core::ByteSpan out,
                                        size_t &size) {
  std::copy(data.begin(), data.end(), out.begin());  // every sub-function is echoed
  size = data.size();
  return ExceptionCode::kNone;
}

}  // namespace supermb
