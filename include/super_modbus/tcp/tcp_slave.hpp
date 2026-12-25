#pragma once

#include <cstdint>
#include "../common/slave_base.hpp"
#include "../common/wire_format_options.hpp"
#include "../transport/byte_transport.hpp"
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
   * @brief Serve one request, if one arrives within `wait_ms`.
   *
   * With `wait_ms` 0 this returns at once when no request is waiting, so it can be called from a loop that has other
   * work to do. A thread that only serves requests passes a longer wait (or kWaitForever) and needs no sleep of its
   * own: it is woken by the transport the moment a request arrives.
   *
   * Once the first bytes of a request are there, the rest of it has 100 ms to arrive.
   *
   * @param transport Where requests come from and replies go to
   * @param wait_ms How long to wait for a request to start: 0 does not wait, kWaitForever has no limit
   * @return true if a request was executed (a broadcast is executed without a reply); false if none arrived, it was
   *         invalid or meant for another unit, or the reply could not be written
   */
  bool Poll(ByteTransport &transport, uint32_t wait_ms = 0);

  /** @brief Answer requests for every unit id. Useful when clients are configured with an id you do not control. */
  void SetAcceptAnyUnitId(bool accept) noexcept { accept_any_unit_id_ = accept; }
  [[nodiscard]] bool GetAcceptAnyUnitId() const noexcept { return accept_any_unit_id_; }

 private:
  bool accept_any_unit_id_{false};
};

}  // namespace supermb
