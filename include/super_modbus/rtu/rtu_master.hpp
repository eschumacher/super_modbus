#pragma once

#include <cstdint>
#include <optional>
#include "../common/master_base.hpp"
#include "../common/wire_format_options.hpp"
#include "../core/client.hpp"
#include "../transport/byte_reader.hpp"
#include "../transport/byte_writer.hpp"
#include "rtu_frame.hpp"
#include "rtu_request.hpp"
#include "rtu_response.hpp"

namespace supermb {

/**
 * @brief Modbus RTU Master/Client: the operations of MasterBase over RTU framing.
 */
class RtuMaster : public MasterBase {
 public:
  /**
   * @brief Construct a Modbus RTU Master
   * @param transport Transport layer for byte I/O
   * @param options Wire format options (byte/word order); default is standard Modbus (BigEndian)
   */
  explicit RtuMaster(ByteTransport &transport, WireFormatOptions options = {})
      : MasterBase(transport, options),
        client_(options.byte_order) {}

  /**
   * @brief Send a custom request and receive response
   * @param request The request to send
   * @param timeout_ms Timeout in milliseconds (0 = no timeout)
   * @return Response (possibly an exception), or empty on error/timeout; see GetLastStatus()
   */
  [[nodiscard]] std::optional<RtuResponse> SendRequest(const RtuRequest &request, uint32_t timeout_ms = 1000);

  /**
   * @brief Receive a response frame
   * @param expected_slave_id Expected slave ID in response
   * @param timeout_ms Timeout in milliseconds (0 = no timeout)
   * @return Response if successful, empty optional on error/timeout
   */
  [[nodiscard]] std::optional<RtuResponse> ReceiveResponse(uint8_t expected_slave_id, uint32_t timeout_ms = 1000);

 private:
  core::Status Exchange(uint8_t unit_id, core::ByteView request, core::ByteView &response, ExceptionCode &exception,
                        uint32_t timeout_ms) override;

  core::ClientSession<core::RtuFraming> client_;
};

}  // namespace supermb
