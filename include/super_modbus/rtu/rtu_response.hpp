#pragma once

#include <cstdint>
#include <span>
#include "../common/modbus_response.hpp"

namespace supermb {

/** @brief Response addressed by slave id (RTU and ASCII). */
class RtuResponse : public ModbusResponse {
 public:
  RtuResponse(uint8_t slave_id, FunctionCode function_code)
      : ModbusResponse(function_code),
        slave_id_(slave_id) {}
  /** @brief From a response PDU, which must not be empty. */
  RtuResponse(uint8_t slave_id, std::span<const uint8_t> pdu)
      : ModbusResponse(pdu),
        slave_id_(slave_id) {}

  [[nodiscard]] uint8_t GetSlaveId() const noexcept { return slave_id_; }

 private:
  uint8_t slave_id_;
};

}  // namespace supermb
