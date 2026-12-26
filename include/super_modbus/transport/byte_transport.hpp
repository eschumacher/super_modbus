#pragma once

#include <cstddef>
#include <cstdint>
#include "../core/span.hpp"

/**
 * @file byte_transport.hpp
 * @brief What the blocking classes need from a serial port, a socket or anything else that carries bytes.
 */

namespace supermb {

/** @brief For ByteTransport::Read(): wait until bytes arrive, however long that takes. */
constexpr uint32_t kWaitForever = 0xFFFFFFFFU;

/**
 * @brief A byte stream in both directions. Implement it for your serial port, socket, USB endpoint, ...
 *
 * The blocking classes (RtuMaster, TcpSlave, ...) have no sleep and no polling loop of their own: when they have to
 * wait for bytes, they wait inside Read(). How promptly Read() returns once bytes are there is therefore the latency
 * of the whole exchange.
 */
class ByteTransport {
 public:
  ByteTransport() = default;
  ByteTransport(const ByteTransport &) = default;
  ByteTransport(ByteTransport &&) = default;
  ByteTransport &operator=(const ByteTransport &) = default;
  ByteTransport &operator=(ByteTransport &&) = default;
  virtual ~ByteTransport() = default;

  /**
   * @brief Read what has arrived, waiting for it if nothing has.
   *
   * Return as soon as there is at least one byte to return; do not wait for `buffer` to fill. Wait in the operating
   * system (poll(), select(), a read timeout, a semaphore given by the receive interrupt), so that the call returns
   * the moment bytes arrive. If the transport has nothing to wait on, derive from PollingTransport instead.
   *
   * The library reads a frame in several pieces. Bytes that do not fit in `buffer` must be returned by the next call,
   * so message-oriented transports (UDP, radio, USB, ...) have to keep the rest of a message.
   *
   * @param buffer Where to put the bytes; at most buffer.size() are read
   * @param timeout_ms How long to wait for the first byte: 0 returns at once, kWaitForever has no limit
   * @return Number of bytes read; 0 if none arrived within `timeout_ms`; negative if the transport failed or the
   *         other side closed the connection
   */
  [[nodiscard]] virtual int Read(core::ByteSpan buffer, uint32_t timeout_ms) = 0;

  /**
   * @brief Write bytes.
   * @return Number of bytes written; anything other than data.size() is treated as a failure
   */
  [[nodiscard]] virtual int Write(core::ByteView data) = 0;

  /** @brief Send whatever Write() has buffered. @return false on failure */
  [[nodiscard]] virtual bool Flush() { return true; }
};

/**
 * @brief For a transport that can only say what has arrived so far, and has nothing to wait on.
 *
 * Implement ReadAvailable(); Read() then waits by asking again every millisecond. That adds up to a millisecond to
 * every exchange, and wakes the thread a thousand times a second while it waits, so implement ByteTransport::Read()
 * with a real wait wherever the platform has one.
 */
class PollingTransport : public ByteTransport {
 public:
  /** @brief Read what has arrived, without waiting. @return As ByteTransport::Read(); 0 if nothing has arrived */
  [[nodiscard]] virtual int ReadAvailable(core::ByteSpan buffer) = 0;

  [[nodiscard]] int Read(core::ByteSpan buffer, uint32_t timeout_ms) final;
};

}  // namespace supermb
