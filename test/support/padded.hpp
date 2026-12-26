#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <vector>

namespace supermb {
namespace test {

/**
 * @brief Bytes that begin with `head` and go on with `fill` up to `size` bytes in all.
 *
 * Made at its full size at once. A short vector that is then resized with a fill value is the same thing, but
 * GCC 15 reports the fill as out of bounds of the short vector (-Warray-bounds, in the path where no new
 * memory is needed, which cannot be taken), and the tests are built with warnings as errors.
 */
inline std::vector<uint8_t> Padded(std::initializer_list<uint8_t> head, size_t size, uint8_t fill) {
  std::vector<uint8_t> bytes(std::max(size, head.size()), fill);
  std::copy(head.begin(), head.end(), bytes.begin());
  return bytes;
}

}  // namespace test
}  // namespace supermb
