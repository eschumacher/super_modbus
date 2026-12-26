#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>
#include "super_modbus/core/core.hpp"

namespace supermb {
namespace test {

using namespace core;  // NOLINT(google-build-using-namespace)

/** @brief A model backed by plain arrays, as an application would write it. */
class ArrayModel : public DataModel {
 public:
  std::array<uint16_t, 200> holding{};
  std::array<uint16_t, 200> input{};
  std::array<bool, 3000> coils{};
  std::vector<uint16_t> fifo;
  std::vector<uint16_t> file;
  int writes = 0;
  std::map<uint8_t, std::string> identity;            // what the device says about itself; none: not supported
  std::map<uint8_t, ExceptionCode> identity_failure;  // objects that cannot be read right now

  ExceptionCode ReadHoldingRegisters(uint16_t address, MutableRegisterView out) override {
    return Read(holding, address, out);
  }
  ExceptionCode ReadInputRegisters(uint16_t address, MutableRegisterView out) override {
    return Read(input, address, out);
  }
  ExceptionCode ReadCoils(uint16_t address, MutableBitView out) override { return Read(coils, address, out); }
  ExceptionCode ReadDiscreteInputs(uint16_t address, MutableBitView out) override { return Read(coils, address, out); }
  ExceptionCode WriteHoldingRegisters(uint16_t address, RegisterView in) override {
    ++writes;
    return Write(holding, address, in);
  }
  ExceptionCode WriteCoils(uint16_t address, BitView in) override {
    ++writes;
    return Write(coils, address, in);
  }
  ExceptionCode ReadFifo(uint16_t /*address*/, MutableRegisterView out, uint16_t &count) override {
    count = static_cast<uint16_t>(fifo.size());
    for (size_t i = 0; i < std::min<size_t>(fifo.size(), out.size()); ++i) {
      out.Set(i, fifo[i]);
    }
    return ExceptionCode::kNone;
  }
  ExceptionCode ReadFileRecord(uint16_t /*file*/, uint16_t record, MutableRegisterView out) override {
    return Read(file, record, out);
  }
  ExceptionCode WriteFileRecord(uint16_t /*file*/, uint16_t record, RegisterView in) override {
    ++writes;
    return Write(file, record, in);
  }
  ExceptionCode ReadExceptionStatus(uint8_t &status) override {
    status = 0x6D;
    return ExceptionCode::kNone;
  }
  ExceptionCode ReportServerId(ByteSpan out, size_t &size) override {
    out[0] = 0x2A;
    out[1] = 0xFF;
    size = 2;
    return ExceptionCode::kNone;
  }
  ExceptionCode ReadDeviceIdObject(uint8_t object_id, ByteView &value) override {
    if (identity.empty()) {
      return ExceptionCode::kIllegalFunction;
    }
    const auto failure = identity_failure.find(object_id);
    if (failure != identity_failure.end()) {
      return failure->second;
    }
    const auto found = identity.find(object_id);
    if (found == identity.end()) {
      return ExceptionCode::kIllegalDataAddress;
    }
    value = ByteView(reinterpret_cast<const uint8_t *>(found->second.data()), found->second.size());
    return ExceptionCode::kNone;
  }
  ExceptionCode HandleCustom(uint8_t function_code, ByteView request, ByteSpan out, size_t &size) override {
    if (function_code != 0x41 && function_code != 0x2B) {
      return ExceptionCode::kIllegalFunction;
    }
    std::reverse_copy(request.begin(), request.end(), out.begin());
    size = request.size();
    return ExceptionCode::kNone;
  }

 private:
  template <typename Store, typename View>
  static ExceptionCode Read(const Store &store, size_t address, View &out) {
    if (address + out.size() > store.size()) {
      return ExceptionCode::kIllegalDataAddress;
    }
    for (size_t i = 0; i < out.size(); ++i) {
      out.Set(i, store[address + i]);
    }
    return ExceptionCode::kNone;
  }
  template <typename Store, typename View>
  static ExceptionCode Write(Store &store, size_t address, const View &in) {
    if (address + in.size() > store.size()) {
      return ExceptionCode::kIllegalDataAddress;
    }
    for (size_t i = 0; i < in.size(); ++i) {
      store[address + i] = in[i];
    }
    return ExceptionCode::kNone;
  }
};

}  // namespace test
}  // namespace supermb
