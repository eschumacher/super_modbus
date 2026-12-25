#pragma once

#include <stddef.h>
#include <stdint.h>

namespace supermb {
namespace core {

/**
 * @brief Minimal non-owning view over contiguous memory.
 *
 * Stands in for std::span so the core builds as C++11 and without a C++ standard library.
 * Converts implicitly from anything with data()/size() (std::span, std::vector, std::array, ...).
 */
template <typename T>
class Span {
 public:
  constexpr Span()
      : data_(nullptr),
        size_(0) {}
  constexpr Span(T *data, size_t size)
      : data_(data),
        size_(size) {}
  template <size_t N>
  constexpr Span(T (&array)[N])  // NOLINT(google-explicit-constructor)
      : data_(array),
        size_(N) {}
  template <typename C, typename = decltype(static_cast<T *>(static_cast<C *>(nullptr)->data()))>
  constexpr Span(C &container)  // NOLINT(google-explicit-constructor)
      : data_(container.data()),
        size_(container.size()) {}
  template <typename C, typename = decltype(static_cast<T *>(static_cast<const C *>(nullptr)->data()))>
  constexpr Span(const C &container)  // NOLINT(google-explicit-constructor)
      : data_(container.data()),
        size_(container.size()) {}

  constexpr T *data() const { return data_; }
  constexpr size_t size() const { return size_; }
  constexpr bool empty() const { return size_ == 0; }
  constexpr T &operator[](size_t index) const { return data_[index]; }
  constexpr T *begin() const { return data_; }
  constexpr T *end() const { return data_ + size_; }

  /** @brief View of the first `count` elements (clamped to size()). */
  constexpr Span First(size_t count) const { return Span(data_, count < size_ ? count : size_); }
  /**
   * @brief View without the first `count` elements (clamped to size()).
   *
   * An empty result still points into (the end of) the original buffer, so its data() can be handed to memcpy().
   */
  constexpr Span Skip(size_t count) const {
    return count < size_ ? Span(data_ + count, size_ - count) : Span(data_ + size_, 0);
  }

 private:
  T *data_;
  size_t size_;
};

using ByteView = Span<const uint8_t>;
using ByteSpan = Span<uint8_t>;

}  // namespace core
}  // namespace supermb
