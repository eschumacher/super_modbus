#pragma once

#include <cstdint>
#include <optional>
#include <utility>
#include "../core/byte_order.hpp"

namespace supermb {

/**
 * @brief Meaning of "count" in MasterBase::ReadFloats(), which reads two registers per float.
 */
enum class FloatCountSemantics {
  /** Count = number of 32-bit floats; wire quantity = 2*count registers */
  CountIsFloatCount,
  /** Count = number of 16-bit registers; return count/2 floats */
  CountIsRegisterCount
};

/**
 * @brief Optional float range for validation and/or slave float storage (start_register, register_count).
 */
using FloatRange = std::pair<uint16_t, uint16_t>;

/**
 * @brief Wire format options for Modbus (byte/word order and optional float semantics).
 */
struct WireFormatOptions {
  ByteOrder byte_order{ByteOrder::BigEndian};
  WordOrder word_order{WordOrder::HighWordFirst};
  /** For ReadFloats(): meaning of count (default CountIsFloatCount). */
  std::optional<FloatCountSemantics> float_count_semantics{};
  /** Optional: only allow float read/write in [start_register, start_register + register_count). */
  std::optional<FloatRange> float_range{};
};

}  // namespace supermb
