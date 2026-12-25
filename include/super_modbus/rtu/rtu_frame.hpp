#pragma once

#include <cstdint>
#include <optional>
#include <vector>
#include "../common/exception_code.hpp"
#include "../common/function_code.hpp"
#include "../common/wire_format_options.hpp"
#include "rtu_request.hpp"
#include "rtu_response.hpp"
#include "../core/span.hpp"

namespace supermb {

/**
 * @brief RTU frame encoder/decoder
 *
 * Handles conversion between byte frames and Modbus RTU request/response objects.
 * Includes CRC calculation and verification.
 */
class RtuFrame {
 public:
  /**
   * @brief Encode a request into an RTU frame with CRC
   * @param request The Modbus request to encode
   * @return Byte vector containing the complete RTU frame (slave_id, function_code, data, CRC)
   */
  [[nodiscard]] static std::vector<uint8_t> EncodeRequest(const RtuRequest &request);

  /**
   * @brief Encode a response into an RTU frame with CRC
   * @param response The Modbus response to encode
   * @return Byte vector containing the complete RTU frame (slave_id, function_code, data, CRC)
   */
  [[nodiscard]] static std::vector<uint8_t> EncodeResponse(const RtuResponse &response);

  /**
   * @brief Decode an RTU frame into a request
   * @param frame Complete RTU frame including CRC
   * @param byte_order Byte order used for 16-bit values in PDU (default: BigEndian)
   * @return Parsed request if frame is valid, empty optional otherwise
   */
  [[nodiscard]] static std::optional<RtuRequest> DecodeRequest(core::Span<const uint8_t> frame,
                                                               ByteOrder byte_order = ByteOrder::BigEndian);

  /**
   * @brief Decode an RTU frame into a response
   * @param frame Complete RTU frame including CRC
   * @return Parsed response if frame is valid, empty optional otherwise
   */
  [[nodiscard]] static std::optional<RtuResponse> DecodeResponse(core::Span<const uint8_t> frame);

  /**
   * @brief Get the minimum frame size for a given function code
   * @param function_code The function code
   * @return Minimum frame size in bytes (including CRC)
   */
  [[nodiscard]] static size_t GetMinFrameSize(FunctionCode function_code);

  /**
   * @brief Check if a request frame appears complete
   * @param frame Partial or complete frame
   * @return true if frame has minimum size for a request, false otherwise
   */
  [[nodiscard]] static bool IsRequestFrameComplete(core::Span<const uint8_t> frame);

  /**
   * @brief Check if a response frame appears complete
   * @param frame Partial or complete frame
   * @return true if frame has minimum size for a response, false otherwise
   */
  [[nodiscard]] static bool IsResponseFrameComplete(core::Span<const uint8_t> frame);

 private:
  static constexpr size_t kMinFrameSize = 4;  // slave_id + function_code + CRC (2 bytes)
};

}  // namespace supermb
