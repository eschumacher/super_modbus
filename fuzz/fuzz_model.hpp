#pragma once

// A small data model for the fuzzers. It answers some addresses, refuses others, and on purpose misreports sizes for a
// few, because a server must stay within its buffers whatever the application behind it does.

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "super_modbus/core/core.hpp"

namespace fuzz {

/** @brief Stop the fuzzer: an invariant of the library does not hold. */
inline void Require(bool condition) {
  if (!condition) {
    abort();  // libFuzzer reports it with the input; so does a test that replays the corpus
  }
}

class Model final : public supermb::core::DataModel {
 public:
  using ExceptionCode = supermb::ExceptionCode;

  Model() {
    memset(registers_, 0, sizeof(registers_));
    memset(wide_registers_, 0, sizeof(wide_registers_));
    memset(bits_, 0, sizeof(bits_));
    memset(text_, 'i', sizeof(text_));
  }

  ExceptionCode ReadCoils(uint16_t address, supermb::core::MutableBitView out) override {
    return ReadBits(address, out);
  }
  ExceptionCode ReadDiscreteInputs(uint16_t address, supermb::core::MutableBitView out) override {
    return ReadBits(address, out);
  }
  ExceptionCode ReadHoldingRegisters(uint16_t address, supermb::core::MutableRegisterView out) override {
    return ReadRegisters(address, out);
  }
  ExceptionCode ReadInputRegisters(uint16_t address, supermb::core::MutableRegisterView out) override {
    return ReadRegisters(address, out);
  }
  ExceptionCode WriteCoils(uint16_t address, supermb::core::BitView values) override {
    if (!InRange(address, values.size())) {
      return ExceptionCode::kIllegalDataAddress;
    }
    for (size_t i = 0; i < values.size(); ++i) {
      bits_[(address + i) % kSize] = values[i];
    }
    return ExceptionCode::kNone;
  }
  ExceptionCode WriteHoldingRegisters(uint16_t address, supermb::core::RegisterView values) override {
    if (!InRange(address, values.size())) {
      return ExceptionCode::kIllegalDataAddress;
    }
    for (size_t i = 0; i < values.size(); ++i) {
      registers_[(address + i) % kSize] = values[i];
    }
    return ExceptionCode::kNone;
  }
  /** @brief The upper quarter of the addresses there are holds 32 bits at each. */
  static bool IsWide(uint16_t address) { return address >= kFirstWide && address < 0x4000; }
  bool IsWideHoldingRegister(uint16_t address) override { return IsWide(address); }
  bool IsWideInputRegister(uint16_t address) override { return IsWide(address); }
  ExceptionCode ReadWideHoldingRegisters(uint16_t address, supermb::core::MutableWideRegisterView out) override {
    if (!InRange(address, out.size())) {
      return ExceptionCode::kIllegalDataAddress;
    }
    for (size_t i = 0; i < out.size(); ++i) {
      out.Set(i, wide_registers_[(address + i) % kWideSize]);
    }
    return ExceptionCode::kNone;
  }
  ExceptionCode ReadWideInputRegisters(uint16_t address, supermb::core::MutableWideRegisterView out) override {
    return ReadWideHoldingRegisters(address, out);
  }
  ExceptionCode WriteWideHoldingRegisters(uint16_t address, supermb::core::WideRegisterView values) override {
    if (!InRange(address, values.size())) {
      return ExceptionCode::kIllegalDataAddress;
    }
    for (size_t i = 0; i < values.size(); ++i) {
      wide_registers_[(address + i) % kWideSize] = values[i];
    }
    return ExceptionCode::kNone;
  }
  ExceptionCode ReadFifo(uint16_t address, supermb::core::MutableRegisterView out, uint16_t &count) override {
    // The low byte is the fill level, which may be more than a queue can report
    count = static_cast<uint16_t>(address & 0xFF);
    for (size_t i = 0; i < out.size() && i < count; ++i) {
      out.Set(i, static_cast<uint16_t>(address + i));
    }
    return (address & 0x8000) != 0 ? ExceptionCode::kIllegalDataAddress : ExceptionCode::kNone;
  }
  ExceptionCode ReadFileRecord(uint16_t file, uint16_t record, supermb::core::MutableRegisterView out) override {
    for (size_t i = 0; i < out.size(); ++i) {
      out.Set(i, static_cast<uint16_t>(file ^ record ^ i));
    }
    return file == 0 ? ExceptionCode::kIllegalDataAddress : ExceptionCode::kNone;
  }
  ExceptionCode WriteFileRecord(uint16_t file, uint16_t /*record*/, supermb::core::RegisterView values) override {
    uint16_t sum = 0;
    for (size_t i = 0; i < values.size(); ++i) {
      sum = static_cast<uint16_t>(sum + values[i]);  // read every value
    }
    return file == 0 || sum == 0xFFFF ? ExceptionCode::kIllegalDataAddress : ExceptionCode::kNone;
  }
  ExceptionCode ReadExceptionStatus(uint8_t &status) override {
    status = 0x5A;
    return ExceptionCode::kNone;
  }
  ExceptionCode ReportServerId(supermb::core::ByteSpan out, size_t &size) override {
    size = report_size_;  // may claim more than `out` holds
    memset(out.data(), 0x11, size < out.size() ? size : out.size());
    return ExceptionCode::kNone;
  }
  ExceptionCode Diagnostics(uint16_t sub_function, supermb::core::ByteView data, supermb::core::ByteSpan out,
                            size_t &size) override {
    size = sub_function == 0xFFFF ? out.size() + 1 : data.size();  // one sub-function claims too much
    memcpy(out.data(), data.data(), data.size() < out.size() ? data.size() : out.size());
    return sub_function == 0x7777 ? ExceptionCode::kServerDeviceBusy : ExceptionCode::kNone;
  }
  ExceptionCode ReadDeviceIdObject(uint8_t object_id, supermb::core::ByteView &value) override {
    // Objects of every length, one that is longer than any response, some that are missing and one that fails
    size_t size = (static_cast<size_t>(object_id) * 37) % 245;
    switch (object_id) {
      case 0:
        size = 5;
        break;
      case 1:
        size = 0;
        break;
      case 2:
        size = supermb::core::kMaxDeviceIdObjectSize;
        break;
      case 3:
        size = supermb::core::kMaxDeviceIdObjectSize + 1;
        break;
      case 4:
        return ExceptionCode::kIllegalDataAddress;
      case 0x99:
        return ExceptionCode::kServerDeviceBusy;
      default:
        if (object_id % 3 != 0) {
          return ExceptionCode::kIllegalDataAddress;
        }
        break;
    }
    value = supermb::core::ByteView(text_, size);
    return ExceptionCode::kNone;
  }
  ExceptionCode HandleCustom(uint8_t function_code, supermb::core::ByteView request, supermb::core::ByteSpan out,
                             size_t &size) override {
    if (function_code < 0x41 || function_code > 0x48) {
      return ExceptionCode::kIllegalFunction;
    }
    size = function_code == 0x48 ? out.size() + 7 : request.size();
    memcpy(out.data(), request.data(), request.size() < out.size() ? request.size() : out.size());
    return ExceptionCode::kNone;
  }

  static constexpr uint16_t kFirstWide = 0x3000;

  /** @brief What ReportServerId() claims to have written. */
  void SetReportSize(size_t size) { report_size_ = size; }

 private:
  static constexpr size_t kSize = 512;
  static constexpr size_t kWideSize = 128;

  static bool InRange(uint16_t address, size_t count) { return address < 0x4000 && address + count <= 0x4000; }

  ExceptionCode ReadBits(uint16_t address, supermb::core::MutableBitView out) {
    if (!InRange(address, out.size())) {
      return ExceptionCode::kIllegalDataAddress;
    }
    for (size_t i = 0; i < out.size(); ++i) {
      out.Set(i, bits_[(address + i) % kSize]);
    }
    return ExceptionCode::kNone;
  }
  ExceptionCode ReadRegisters(uint16_t address, supermb::core::MutableRegisterView out) {
    if (!InRange(address, out.size())) {
      return ExceptionCode::kIllegalDataAddress;
    }
    for (size_t i = 0; i < out.size(); ++i) {
      out.Set(i, registers_[(address + i) % kSize]);
    }
    return ExceptionCode::kNone;
  }

  uint16_t registers_[kSize];
  uint32_t wide_registers_[kWideSize];
  bool bits_[kSize];
  uint8_t text_[supermb::core::kMaxDeviceIdObjectSize + 1];
  size_t report_size_ = 2;
};

}  // namespace fuzz
