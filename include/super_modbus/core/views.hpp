#pragma once

#include <stddef.h>
#include <stdint.h>
#include "../common/byte_order.hpp"

namespace supermb {
namespace core {

/** @brief Read a 16-bit value from two wire bytes. */
inline uint16_t LoadU16(const uint8_t *in, ByteOrder order) {
  const uint16_t first = in[0];
  const uint16_t second = in[1];
  return order == ByteOrder::BigEndian ? static_cast<uint16_t>((first << 8) | second)
                                       : static_cast<uint16_t>((second << 8) | first);
}

/** @brief Write a 16-bit value as two wire bytes. */
inline void StoreU16(uint16_t value, ByteOrder order, uint8_t *out) {
  const uint8_t high = static_cast<uint8_t>(value >> 8);
  const uint8_t low = static_cast<uint8_t>(value & 0xFF);
  out[0] = order == ByteOrder::BigEndian ? high : low;
  out[1] = order == ByteOrder::BigEndian ? low : high;
}

/** @brief Read-only registers, decoded on access straight from the wire bytes. */
class RegisterView {
 public:
  RegisterView()
      : bytes_(nullptr),
        size_(0),
        order_(ByteOrder::BigEndian) {}
  RegisterView(const uint8_t *bytes, uint16_t size, ByteOrder order)
      : bytes_(bytes),
        size_(size),
        order_(order) {}
  uint16_t size() const { return size_; }
  uint16_t operator[](size_t index) const { return LoadU16(bytes_ + index * 2, order_); }

 private:
  const uint8_t *bytes_;
  uint16_t size_;
  ByteOrder order_;
};

/** @brief Writable registers, encoded on Set() straight into the wire bytes. */
class MutableRegisterView {
 public:
  MutableRegisterView(uint8_t *bytes, uint16_t size, ByteOrder order)
      : bytes_(bytes),
        size_(size),
        order_(order) {}
  uint16_t size() const { return size_; }
  void Set(size_t index, uint16_t value) { StoreU16(value, order_, bytes_ + index * 2); }

 private:
  uint8_t *bytes_;
  uint16_t size_;
  ByteOrder order_;
};

/** @brief Read-only coils/discrete inputs, packed eight to a byte as on the wire. */
class BitView {
 public:
  BitView()
      : bytes_(nullptr),
        size_(0) {}
  BitView(const uint8_t *bytes, uint16_t size)
      : bytes_(bytes),
        size_(size) {}
  uint16_t size() const { return size_; }
  bool operator[](size_t index) const { return ((bytes_[index / 8] >> (index % 8)) & 1) != 0; }

 private:
  const uint8_t *bytes_;
  uint16_t size_;
};

/** @brief Writable coils/discrete inputs, packed eight to a byte as on the wire. */
class MutableBitView {
 public:
  MutableBitView(uint8_t *bytes, uint16_t size)
      : bytes_(bytes),
        size_(size) {}
  uint16_t size() const { return size_; }
  void Set(size_t index, bool value) {
    const uint8_t mask = static_cast<uint8_t>(1U << (index % 8));
    uint8_t &byte = bytes_[index / 8];
    byte = static_cast<uint8_t>(value ? (byte | mask) : (byte & ~mask));
  }

 private:
  uint8_t *bytes_;
  uint16_t size_;
};

}  // namespace core
}  // namespace supermb
