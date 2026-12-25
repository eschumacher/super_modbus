#pragma once

#include <cstdint>
#include "../common/slave_base.hpp"
#include "../common/wire_format_options.hpp"
#include "../rtu/rtu_request.hpp"
#include "../rtu/rtu_response.hpp"
#include "../transport/byte_reader.hpp"
#include "../transport/byte_writer.hpp"

namespace supermb {

/**
 * @brief Modbus ASCII Slave/Server: blocking wrapper around core::Server with a built-in register store.
 */
class AsciiSlave : public SlaveBase {
 public:
  explicit AsciiSlave(uint8_t slave_id, WireFormatOptions options = {})
      : SlaveBase(slave_id, options) {}

  /**
   * @brief Process a Modbus ASCII request and return response
   */
  RtuResponse Process(const RtuRequest &request);

  /**
   * @brief Process incoming ASCII frame from transport and send response
   */
  bool ProcessIncomingFrame(ByteTransport &transport, uint32_t timeout_ms = 1000);

  /**
   * @brief Poll transport for incoming frames and process them
   */
  bool Poll(ByteTransport &transport);
};

}  // namespace supermb
