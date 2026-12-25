/**
 * @file posix_wait.hpp
 * @brief Waiting for a file descriptor to become readable, for the POSIX transports in this directory.
 */

#pragma once

#include <poll.h>
#include <cerrno>
#include <climits>
#include <cstdint>
#include "super_modbus/transport/byte_transport.hpp"

namespace supermb {

/**
 * @brief Wait in the kernel until `fd` has something to read: the call returns the moment bytes arrive.
 * @param timeout_ms As for ByteTransport::Read(): 0 does not wait, kWaitForever has no limit
 * @return 1 if readable (or closed by the peer, which a read then reports), 0 if the time is up, -1 on error
 */
inline int WaitReadable(int fd, uint32_t timeout_ms) {
  struct pollfd watched = {fd, POLLIN, 0};
  const int timeout = timeout_ms == kWaitForever ? -1 : timeout_ms > INT_MAX ? INT_MAX : static_cast<int>(timeout_ms);
  for (;;) {
    const int ready = ::poll(&watched, 1, timeout);
    if (ready >= 0) {
      return ready > 0 ? 1 : 0;
    }
    if (errno != EINTR) {
      return -1;
    }
  }
}

}  // namespace supermb
