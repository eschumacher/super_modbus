#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include "byte_transport.hpp"

/**
 * @file serial_transport.hpp
 * @brief Serial ports as a ByteTransport, for Linux, macOS, the BSDs and Windows. Part of `super-modbus-transports`.
 *
 *     supermb::SerialTransport port("/dev/ttyUSB0", 19200);          // or "COM3"; 8 data bits, even parity, 1 stop bit
 *     if (!port.IsOpen()) { ... }
 *     supermb::RtuMaster master(port);
 *
 *     supermb::SerialTransport ascii("/dev/ttyUSB0", 9600, 'E', 7);  // Modbus ASCII is usually 7 data bits
 */

namespace supermb {

/**
 * @brief A serial port in raw mode: no flow control, no translation of any byte.
 *
 * Read() waits in the operating system, for at most the time it is given, and returns as soon as bytes arrive.
 * Flush() returns when everything written has left the port.
 *
 * One thread at a time. On Windows in particular, a Read() that is waiting holds up a Write() from another thread.
 */
class SerialTransport final : public ByteTransport {
 public:
  /** @brief Not open: Read() and Write() fail. */
  SerialTransport() = default;

  /**
   * @brief Open a port; IsOpen() says whether it worked.
   * @param port "/dev/ttyUSB0", "/dev/cu.usbserial-1410", "COM3", ...
   * @param baud_rate One of the standard rates the system supports, from 50 upwards
   * @param parity 'E' (the Modbus default), 'O' or 'N'
   * @param data_bits 5 to 8
   * @param stop_bits 1 or 2. Modbus asks for 2 when there is no parity.
   */
  SerialTransport(const std::string &port, uint32_t baud_rate, char parity = 'E', int data_bits = 8, int stop_bits = 1);

  ~SerialTransport() override;
  SerialTransport(const SerialTransport &) = delete;
  SerialTransport &operator=(const SerialTransport &) = delete;
  SerialTransport(SerialTransport &&other) noexcept;
  SerialTransport &operator=(SerialTransport &&other) noexcept;

  /** @brief Open a port (after closing the one that was open). @return false if it could not be opened or set up */
  bool Open(const std::string &port, uint32_t baud_rate, char parity = 'E', int data_bits = 8, int stop_bits = 1);
  [[nodiscard]] bool IsOpen() const noexcept { return handle_ != -1; }
  void Close() noexcept;

  /**
   * @brief The port, for your own event loop: a file descriptor on POSIX systems, a HANDLE on Windows; -1 if closed.
   * @note Read() takes what the port has in one piece and hands it out as asked, so bytes can be waiting here
   *       while the port has none: before you wait on the port, check Buffered(), or read until Read() returns 0.
   */
  [[nodiscard]] std::intptr_t Handle() const noexcept { return handle_; }

  /** @brief Bytes that have been received from the port and not yet been read. */
  [[nodiscard]] size_t Buffered() const noexcept { return size_ - position_; }

  /** @brief Throw away what has been received and not read yet, for example the noise from plugging in a cable. */
  void DiscardInput() noexcept;

  /** @return Bytes read; 0 if none arrived in time; negative if the port failed or is gone (USB adapter unplugged) */
  [[nodiscard]] int Read(core::ByteSpan buffer, uint32_t timeout_ms) override;
  /** @return Bytes written, or negative if the port failed */
  [[nodiscard]] int Write(core::ByteView data) override;
  /** @brief Wait until everything written has been transmitted. */
  [[nodiscard]] bool Flush() override;

 private:
  std::intptr_t handle_{-1};     // a file descriptor on POSIX systems, a HANDLE on Windows
  uint32_t read_timeout_ms_{0};  // Windows: the timeout the port is currently set to
  bool read_timeout_set_{false};
  std::array<uint8_t, 256> buffer_{};  // what has arrived and has not been asked for yet
  size_t position_{0};
  size_t size_{0};
};

}  // namespace supermb
