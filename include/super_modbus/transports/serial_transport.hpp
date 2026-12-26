#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include "../blocking/byte_transport.hpp"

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

/** @brief Who switches an RS-485 transceiver between sending and receiving. */
enum class Rs485Mode : uint8_t {
  /** Nobody here: the adapter does it by itself, as USB adapters do, or the line is RS-232 or RS-422. */
  kOff,
  /**
   * The serial driver, which raises RTS for exactly as long as a frame takes to send. The accurate way, where there
   * is one: Linux ports whose driver supports RS-485 (most UARTs of embedded boards), and Windows.
   */
  kDriver,
  /**
   * This transport: it sets RTS, writes, waits until the frame has left the port, and sets RTS back. It works on
   * every port that has an RTS line, but only as accurately as the system reports "sent": Write() returns when the
   * frame is out, and the first bytes of a fast device's reply can be lost if RTS is given back late. Prefer
   * kDriver where the port offers it.
   */
  kRts
};

/** @brief How an RS-485 transceiver is switched; see SerialTransport::SetRs485(). */
struct Rs485Settings {
  Rs485Mode mode{Rs485Mode::kOff};
  /** @brief The level of RTS that enables the transmitter. High on most hardware. */
  bool rts_high_to_send{true};
  /** @brief Time for the transmitter to turn on before the first bit. */
  uint32_t delay_before_send_ms{0};
  /** @brief Time to keep the transmitter on after the last bit. */
  uint32_t delay_after_send_ms{0};
};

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

  /**
   * @brief Say how the RS-485 transceiver on this port is switched to sending; see Rs485Mode. Off after Open().
   *
   * Needed where RTS is wired to the transceiver's driver-enable pin and nothing else moves it. Not needed with
   * adapters that switch by themselves.
   *
   * @return false, with the port left as it was, if it is not open or cannot do what is asked: kDriver on a port
   *         whose driver has no RS-485 support (and on macOS and the BSDs, which have none), kRts on a port without
   *         an RTS line, and on Windows kDriver with anything but RTS high to send and no delays
   */
  bool SetRs485(const Rs485Settings &settings);
  [[nodiscard]] const Rs485Settings &GetRs485() const noexcept { return rs485_; }

  /** @return Bytes read; 0 if none arrived in time; negative if the port failed or is gone (USB adapter unplugged) */
  [[nodiscard]] int Read(core::ByteSpan buffer, uint32_t timeout_ms) override;
  /**
   * @return Bytes written, or negative if the port failed. With Rs485Mode::kRts this returns when the bytes have
   *         been transmitted.
   */
  [[nodiscard]] int Write(core::ByteView data) override;
  /** @brief Wait until everything written has been transmitted. */
  [[nodiscard]] bool Flush() override;

 private:
  std::intptr_t handle_{-1};     // a file descriptor on POSIX systems, a HANDLE on Windows
  uint32_t read_timeout_ms_{0};  // Windows: the timeout the port is currently set to
  bool read_timeout_set_{false};
  Rs485Settings rs485_{};
  std::array<uint8_t, 256> buffer_{};  // what has arrived and has not been asked for yet
  size_t position_{0};
  size_t size_{0};
};

}  // namespace supermb
