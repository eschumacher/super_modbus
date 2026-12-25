#pragma once

#include <cstdint>
#include <span>
#include <vector>
#include "exception_code.hpp"
#include "function_code.hpp"

namespace supermb {

/**
 * @brief Function code and data (or exception) of a response: everything that does not depend on the transport.
 *
 * For historical reasons GetExceptionCode() returns kAcknowledge on success, which is also the value of the genuine
 * Modbus exception 05. Use IsException() to tell them apart.
 */
class ModbusResponse {
 public:
  [[nodiscard]] FunctionCode GetFunctionCode() const noexcept { return function_code_; }
  [[nodiscard]] ExceptionCode GetExceptionCode() const noexcept { return exception_code_; }
  [[nodiscard]] bool IsException() const noexcept { return is_exception_; }
  [[nodiscard]] std::vector<uint8_t> GetData() const { return data_; }

  /** @brief Set the outcome; here kAcknowledge means success. See SetException() for exception 05. */
  void SetExceptionCode(const ExceptionCode &exception_code) noexcept {
    exception_code_ = exception_code;
    is_exception_ = exception_code != ExceptionCode::kNone && exception_code != ExceptionCode::kAcknowledge;
  }
  /** @brief Make this an exception response, whatever the code. */
  void SetException(ExceptionCode exception_code) noexcept {
    exception_code_ = exception_code;
    is_exception_ = true;
  }

  void SetData(const std::vector<uint8_t> &data) { data_ = data; }
  void EmplaceBack(uint8_t data) { data_.emplace_back(data); }

  /** @brief Function code and data, or exception function code and exception code. */
  [[nodiscard]] std::vector<uint8_t> ToPdu() const {
    const auto function_code = static_cast<uint8_t>(function_code_);
    if (is_exception_) {
      return {static_cast<uint8_t>(function_code | kExceptionFunctionCodeMask), static_cast<uint8_t>(exception_code_)};
    }
    std::vector<uint8_t> pdu{function_code};
    pdu.insert(pdu.end(), data_.begin(), data_.end());
    return pdu;
  }

 protected:
  explicit ModbusResponse(FunctionCode function_code)
      : function_code_(function_code) {}
  /** @brief From a PDU, which must not be empty. */
  explicit ModbusResponse(std::span<const uint8_t> pdu)
      : function_code_(static_cast<FunctionCode>(pdu[0] & kFunctionCodeMask)) {
    if ((pdu[0] & kExceptionFunctionCodeMask) != 0) {
      SetException(pdu.size() > 1 ? static_cast<ExceptionCode>(pdu[1]) : ExceptionCode::kNone);
    } else {
      SetExceptionCode(ExceptionCode::kAcknowledge);
      data_.assign(pdu.begin() + 1, pdu.end());
    }
  }
  ModbusResponse(const ModbusResponse &) = default;
  ModbusResponse(ModbusResponse &&) = default;
  ModbusResponse &operator=(const ModbusResponse &) = default;
  ModbusResponse &operator=(ModbusResponse &&) = default;
  ~ModbusResponse() = default;

 private:
  FunctionCode function_code_;
  ExceptionCode exception_code_{ExceptionCode::kNone};
  bool is_exception_{false};
  std::vector<uint8_t> data_{};
};

}  // namespace supermb
