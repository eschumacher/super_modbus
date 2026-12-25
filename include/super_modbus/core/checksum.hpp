#pragma once

#include <stddef.h>
#include <stdint.h>
#include "span.hpp"

namespace supermb {
namespace core {

constexpr uint16_t kCrc16Init = 0xFFFF;

/** @brief Feed one byte into a running Modbus CRC-16 (start from kCrc16Init). */
inline uint16_t UpdateCrc16(uint16_t crc, uint8_t byte) {
  crc = static_cast<uint16_t>(crc ^ byte);
  for (uint8_t i = 0; i < 8; ++i) {
    crc = static_cast<uint16_t>((crc & 1U) != 0 ? (crc >> 1) ^ 0xA001U : crc >> 1);
  }
  return crc;
}

/** @brief Modbus RTU CRC-16. Over a whole frame including its trailing CRC the result is 0. */
inline uint16_t Crc16(ByteView data) {
  uint16_t crc = kCrc16Init;
  for (uint8_t byte : data) {
    // cppcheck-suppress useStlAlgorithm ; the core does not use the standard library
    crc = UpdateCrc16(crc, byte);
  }
  return crc;
}

/** @brief Modbus ASCII LRC. Over a whole frame including its trailing LRC the byte sum is 0. */
inline uint8_t Lrc8(ByteView data) {
  uint8_t sum = 0;
  for (uint8_t byte : data) {
    // cppcheck-suppress useStlAlgorithm ; the core does not use the standard library
    sum = static_cast<uint8_t>(sum + byte);
  }
  return static_cast<uint8_t>(0U - sum);
}

}  // namespace core
}  // namespace supermb
