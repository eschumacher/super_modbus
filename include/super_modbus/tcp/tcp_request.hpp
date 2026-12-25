#pragma once

#include <cstdint>
#include "../common/modbus_request.hpp"

namespace supermb {

/** @brief Request addressed by unit id and matched to its response by transaction id (TCP and UDP). */
class TcpRequest : public ModbusRequest {
 public:
  struct Header {
    uint16_t transaction_id;
    uint8_t unit_id;
    FunctionCode function_code;
  };

  explicit TcpRequest(Header header, ByteOrder byte_order = ByteOrder::BigEndian)
      : ModbusRequest(header.function_code, byte_order),
        transaction_id_(header.transaction_id),
        unit_id_(header.unit_id) {}

  [[nodiscard]] uint16_t GetTransactionId() const { return transaction_id_; }
  [[nodiscard]] uint8_t GetUnitId() const { return unit_id_; }

 private:
  uint16_t transaction_id_;
  uint8_t unit_id_;
};

}  // namespace supermb
