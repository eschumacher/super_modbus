#pragma once

#include <cstdint>
#include "../common/slave_base.hpp"
#include "../common/wire_format_options.hpp"
#include "../transport/byte_reader.hpp"
#include "../transport/byte_writer.hpp"
#include "tcp_request.hpp"
#include "tcp_response.hpp"

namespace supermb {

// Default timeout for frame processing (1 second)
static constexpr uint32_t kDefaultTcpFrameTimeoutMs = 1000;

/**
 * @brief Modbus TCP Slave/Server: blocking wrapper around core::Server with a built-in register store.
 *
 * Answers requests addressed to its own unit id, and to 0 and 255, which over TCP mean "the device I am connected to".
 */
class TcpSlave : public SlaveBase {
 public:
  explicit TcpSlave(uint8_t unit_id, WireFormatOptions options = {})
      : SlaveBase(unit_id, options) {}

  /**
   * @brief Process a Modbus request and return response
   * @param request The request to process
   * @return Response to the request
   */
  TcpResponse Process(const TcpRequest &request);

  /**
   * @brief Process incoming frame from transport and send response
   * @param transport Transport layer for reading frames and writing responses
   * @param timeout_ms Timeout in milliseconds (0 = no timeout)
   * @return true if a frame was processed, false if no frame or error
   */
  bool ProcessIncomingFrame(ByteTransport &transport, uint32_t timeout_ms = kDefaultTcpFrameTimeoutMs);

  /**
   * @brief Poll transport for incoming frames and process them
   * @param transport Transport layer for reading frames and writing responses
   * @return true if a frame was processed, false if no frame available
   */
  bool Poll(ByteTransport &transport);

  /** @brief Answer requests for every unit id. Useful when clients are configured with an id you do not control. */
  void SetAcceptAnyUnitId(bool accept) noexcept { accept_any_unit_id_ = accept; }
  [[nodiscard]] bool GetAcceptAnyUnitId() const noexcept { return accept_any_unit_id_; }

 private:
  bool accept_any_unit_id_{false};
};

}  // namespace supermb
