#pragma once

namespace supermb {

/**
 * @brief Byte order for 16-bit values on the wire (per-register).
 */
enum class ByteOrder {
  /** High byte first (standard Modbus, big-endian) */
  BigEndian,
  /** Low byte first (e.g. Enron Modbus, little-endian) */
  LittleEndian
};

/**
 * @brief Word order for 32-bit values (two consecutive 16-bit registers).
 */
enum class WordOrder {
  /** High 16-bit word first (register N = high word, N+1 = low word) */
  HighWordFirst,
  /** Low 16-bit word first (register N = low word, N+1 = high word) */
  LowWordFirst
};

}  // namespace supermb
