#pragma once

#include <cstdint>
#include "../core/checksum.hpp"
#include "../core/span.hpp"

namespace supermb {

/**
 * @brief Calculate CRC-16 for Modbus RTU frames
 *
 * Modbus RTU uses CRC-16 with polynomial 0x8005 (reversed: 0xA001)
 * Initial value: 0xFFFF
 *
 * @param data Data to calculate CRC for
 * @return 16-bit CRC value (little-endian order for Modbus)
 */
[[nodiscard]] inline uint16_t CalculateCrc16(core::Span<const uint8_t> data) {
  return core::Crc16(data);
}

/**
 * @brief Verify CRC-16 of a Modbus RTU frame
 *
 * @param frame Complete frame including CRC bytes (last 2 bytes)
 * @return true if CRC is valid, false otherwise
 */
[[nodiscard]] inline bool VerifyCrc16(core::Span<const uint8_t> frame) {
  if (frame.size() < 2) {
    return false;
  }

  // Calculate CRC for all bytes except the last 2 (which are the CRC)
  auto data_span = frame.First(frame.size() - 2);
  uint16_t calculated_crc = CalculateCrc16(data_span);

  // Extract CRC from frame (little-endian: low byte first, then high byte)
  uint16_t frame_crc =
      static_cast<uint16_t>(frame[frame.size() - 2]) | (static_cast<uint16_t>(frame[frame.size() - 1]) << 8);

  return calculated_crc == frame_crc;
}

}  // namespace supermb
