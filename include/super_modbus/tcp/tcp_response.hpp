#pragma once

#include <cstdint>
#include "../common/modbus_response.hpp"
#include "../core/span.hpp"

namespace supermb {

/** @brief Response addressed by unit id and matched to its request by transaction id (TCP and UDP). */
class TcpResponse : public ModbusResponse {
 public:
  TcpResponse(uint16_t transaction_id, uint8_t unit_id, FunctionCode function_code)
      : ModbusResponse(function_code),
        transaction_id_(transaction_id),
        unit_id_(unit_id) {}
  /** @brief From a response PDU, which must not be empty. */
  TcpResponse(uint16_t transaction_id, uint8_t unit_id, core::Span<const uint8_t> pdu)
      : ModbusResponse(pdu),
        transaction_id_(transaction_id),
        unit_id_(unit_id) {}

  [[nodiscard]] uint16_t GetTransactionId() const noexcept { return transaction_id_; }
  [[nodiscard]] uint8_t GetUnitId() const noexcept { return unit_id_; }

 private:
  uint16_t transaction_id_;
  uint8_t unit_id_;
};

}  // namespace supermb
