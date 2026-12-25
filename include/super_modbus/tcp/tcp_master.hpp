#pragma once

#include <cstdint>
#include <optional>
#include "../common/master_base.hpp"
#include "../common/wire_format_options.hpp"
#include "../core/client.hpp"
#include "../transport/byte_reader.hpp"
#include "../transport/byte_writer.hpp"
#include "tcp_frame.hpp"
#include "tcp_request.hpp"
#include "tcp_response.hpp"

namespace supermb {

/**
 * @brief Modbus TCP Master/Client: the operations of MasterBase over TCP framing.
 */
class TcpMaster : public MasterBase {
 public:
  /**
   * @brief Construct a Modbus TCP Master
   * @param transport Transport layer for byte I/O
   * @param options Wire format options (byte/word order); default is standard Modbus (BigEndian)
   */
  explicit TcpMaster(ByteTransport &transport, WireFormatOptions options = {})
      : MasterBase(transport, options),
        client_(options.byte_order) {}

  /**
   * @brief Send a custom request and receive response
   * @param request The request to send
   * @param timeout_ms Timeout in milliseconds (0 = no timeout)
   * @return Response (possibly an exception), or empty on error/timeout; see GetLastStatus()
   */
  [[nodiscard]] std::optional<TcpResponse> SendRequest(const TcpRequest &request, uint32_t timeout_ms = 1000);

  /**
   * @brief Receive a response frame
   * @param expected_transaction_id Expected transaction ID in response
   * @param timeout_ms Timeout in milliseconds (0 = no timeout)
   * @return Response if successful, empty optional on error/timeout
   */
  [[nodiscard]] std::optional<TcpResponse> ReceiveResponse(uint16_t expected_transaction_id,
                                                           uint32_t timeout_ms = 1000);

  /**
   * @brief Get the next transaction ID (auto-increments)
   * @return Next transaction ID
   */
  [[nodiscard]] uint16_t GetNextTransactionId() { return next_transaction_id_++; }

 private:
  core::Status Exchange(uint8_t unit_id, core::ByteView request, core::ByteView &response, ExceptionCode &exception,
                        uint32_t timeout_ms) override;

  core::ClientSession<core::MbapFraming> client_;
  uint16_t next_transaction_id_{1};
};

}  // namespace supermb
