#pragma once

#include <cstdint>
#include "../core/checksum.hpp"
#include "../core/span.hpp"

namespace supermb {

/**
 * @brief Calculate LRC-8 (Longitudinal Redundancy Check) for Modbus ASCII frames
 *
 * Modbus ASCII uses LRC instead of CRC-16. The LRC is calculated as:
 * LRC = 256 - (sum of all data bytes) & 0xFF
 *
 * @param data Data to calculate LRC for (slave_id, function_code, data)
 * @return 8-bit LRC value
 */
[[nodiscard]] inline uint8_t CalculateLrc8(core::Span<const uint8_t> data) {
  return core::Lrc8(data);
}

/**
 * @brief Verify LRC-8 of a Modbus ASCII PDU (data including LRC byte)
 *
 * The last byte of the data is the LRC. Verification: sum of all bytes (including LRC) should be 0.
 *
 * @param pdu PDU including LRC as last byte
 * @return true if LRC is valid, false otherwise
 */
[[nodiscard]] inline bool VerifyLrc8(core::Span<const uint8_t> pdu) {
  if (pdu.empty()) {
    return false;
  }
  return core::Lrc8(pdu) == 0;
}

}  // namespace supermb
