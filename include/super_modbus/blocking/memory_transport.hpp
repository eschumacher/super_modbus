#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>
#include "byte_transport.hpp"

namespace supermb {

/**
 * @brief A transport made of two buffers, for tests: what you put in with SetReadData() is read, and what is written
 *        can be looked at with GetWrittenData().
 *
 * It is not connected to anything and not thread-safe. A Read() that finds nothing waits out its timeout, as a real
 * transport would when the other side stays silent.
 */
class MemoryTransport : public PollingTransport {
 public:
  static constexpr size_t kDefaultInitialCapacity = 256;

  explicit MemoryTransport(size_t initial_capacity = kDefaultInitialCapacity) {
    read_buffer_.reserve(initial_capacity);
    write_buffer_.reserve(initial_capacity);
  }

  [[nodiscard]] int ReadAvailable(core::ByteSpan buffer) override {
    const size_t count = std::min(buffer.size(), read_buffer_.size() - read_pos_);
    std::copy_n(read_buffer_.begin() + static_cast<std::ptrdiff_t>(read_pos_), count, buffer.begin());
    read_pos_ += count;
    return static_cast<int>(count);
  }

  [[nodiscard]] int Write(core::ByteView data) override {
    write_buffer_.insert(write_buffer_.end(), data.begin(), data.end());
    return static_cast<int>(data.size());
  }

  /** @brief Whether there is something left to read. */
  [[nodiscard]] bool HasData() const { return read_pos_ < read_buffer_.size(); }
  /** @brief How many bytes are left to read. */
  [[nodiscard]] size_t AvailableBytes() const { return read_buffer_.size() - read_pos_; }

  /** @brief Replace the bytes that Read() returns. */
  void SetReadData(core::ByteView data) {
    read_buffer_.assign(data.begin(), data.end());
    read_pos_ = 0;
  }

  /** @brief Everything written since the last ClearWriteBuffer(). The view is valid until the next write. */
  [[nodiscard]] core::ByteView GetWrittenData() const { return {write_buffer_.data(), write_buffer_.size()}; }

  void ClearWriteBuffer() { write_buffer_.clear(); }

  /** @brief Make Read() start again from the first byte given to SetReadData(). */
  void ResetReadPosition() { read_pos_ = 0; }

 private:
  std::vector<uint8_t> read_buffer_;
  size_t read_pos_{0};
  std::vector<uint8_t> write_buffer_;
};

}  // namespace supermb
