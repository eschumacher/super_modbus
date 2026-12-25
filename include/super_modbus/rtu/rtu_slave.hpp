#pragma once

#include <cstdint>
#include "../common/slave_base.hpp"
#include "../common/wire_format_options.hpp"
#include "../transport/byte_transport.hpp"
#include "rtu_request.hpp"
#include "rtu_response.hpp"

namespace supermb {

// Default timeout for frame processing (1 second)
static constexpr uint32_t kDefaultFrameTimeoutMs = 1000;

/**
 * @brief Modbus RTU Slave/Server: blocking wrapper around core::Server with a built-in register store.
 */
class RtuSlave : public SlaveBase {
 public:
  explicit RtuSlave(uint8_t slave_id, WireFormatOptions options = {})
      : SlaveBase(slave_id, options) {}

  /**
   * @brief Process a Modbus request and return response
   * @param request The request to process
   * @return Response to the request
   */
  RtuResponse Process(const RtuRequest &request);

  /**
   * @brief Process incoming frame from transport and send response
   * @param transport Transport layer for reading frames and writing responses
   * @param timeout_ms Timeout in milliseconds (0 = no timeout)
   * @return true if a frame was processed, false if no frame or error
   */
  bool ProcessIncomingFrame(ByteTransport &transport, uint32_t timeout_ms = kDefaultFrameTimeoutMs);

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
};

}  // namespace supermb
