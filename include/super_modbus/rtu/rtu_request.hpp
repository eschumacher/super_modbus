#pragma once

#include <cstdint>
#include "../common/modbus_request.hpp"

namespace supermb {

/** @brief Request addressed by slave id (RTU and ASCII). */
class RtuRequest : public ModbusRequest {
 public:
  struct Header {
    uint8_t slave_id;
    FunctionCode function_code;
  };

  explicit RtuRequest(Header header, ByteOrder byte_order = ByteOrder::BigEndian)
      : ModbusRequest(header.function_code, byte_order),
        slave_id_(header.slave_id) {}

  [[nodiscard]] uint8_t GetSlaveId() const { return slave_id_; }

 private:
  uint8_t slave_id_;
};

}  // namespace supermb
