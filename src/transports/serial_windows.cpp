// Serial ports on Windows (the Win32 communications functions).

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <algorithm>
#include <utility>
#include "rs485.hpp"
#include "super_modbus/transports/serial_transport.hpp"

namespace supermb {

namespace {

HANDLE ToHandle(std::intptr_t handle) {
  return reinterpret_cast<HANDLE>(handle);  // NOLINT(performance-no-int-to-ptr): how Win32 handles are stored
}

bool Configure(HANDLE port, uint32_t baud_rate, char parity, int data_bits, int stop_bits) {
  DCB settings{};
  settings.DCBlength = sizeof(settings);
  if (data_bits < 5 || data_bits > 8 || (stop_bits != 1 && stop_bits != 2) || ::GetCommState(port, &settings) == 0) {
    return false;
  }
  settings.BaudRate = baud_rate;
  settings.ByteSize = static_cast<BYTE>(data_bits);
  settings.StopBits = stop_bits == 2 ? TWOSTOPBITS : ONESTOPBIT;
  switch (parity) {
    case 'E':
    case 'e':
      settings.Parity = EVENPARITY;
      break;
    case 'O':
    case 'o':
      settings.Parity = ODDPARITY;
      break;
    case 'N':
    case 'n':
      settings.Parity = NOPARITY;
      break;
    default:
      return false;
  }
  // Raw: every byte arrives as it was sent, and no line or character controls the flow
  settings.fBinary = TRUE;
  settings.fParity = settings.Parity != NOPARITY;
  settings.fOutxCtsFlow = FALSE;
  settings.fOutxDsrFlow = FALSE;
  settings.fDsrSensitivity = FALSE;
  settings.fDtrControl = DTR_CONTROL_ENABLE;
  settings.fRtsControl = RTS_CONTROL_ENABLE;
  settings.fOutX = FALSE;
  settings.fInX = FALSE;
  settings.fErrorChar = FALSE;
  settings.fNull = FALSE;
  settings.fAbortOnError = FALSE;
  return ::SetCommState(port, &settings) != 0;
}

int WriteAll(HANDLE port, core::ByteView data) {
  size_t written = 0;
  while (written < data.size()) {
    DWORD count = 0;
    if (::WriteFile(port, data.data() + written, static_cast<DWORD>(data.size() - written), &count, nullptr) == 0 ||
        count == 0) {
      return -1;
    }
    written += count;
  }
  return static_cast<int>(written);
}

/** @brief The port, as the RS-485 sequence needs it. */
struct RtsLine {
  HANDLE port;

  bool SetRts(bool high) const { return ::EscapeCommFunction(port, high ? SETRTS : CLRRTS) != 0; }
  static void Wait(uint32_t ms) { ::Sleep(ms); }
  int Write(core::ByteView data) const { return WriteAll(port, data); }
  bool Drain() const { return ::FlushFileBuffers(port) != 0; }
};

}  // namespace

SerialTransport::SerialTransport(const std::string &port, uint32_t baud_rate, char parity, int data_bits,
                                 int stop_bits) {
  (void)Open(port, baud_rate, parity, data_bits, stop_bits);
}

SerialTransport::~SerialTransport() {
  Close();
}

SerialTransport::SerialTransport(SerialTransport &&other) noexcept
    : handle_(other.handle_),
      read_timeout_ms_(other.read_timeout_ms_),
      read_timeout_set_(other.read_timeout_set_),
      rs485_(other.rs485_),
      buffer_(other.buffer_),
      position_(other.position_),
      size_(other.size_) {
  other.handle_ = -1;
  other.position_ = other.size_ = 0;
}

SerialTransport &SerialTransport::operator=(SerialTransport &&other) noexcept {
  if (this != &other) {
    Close();
    handle_ = other.handle_;
    read_timeout_ms_ = other.read_timeout_ms_;
    read_timeout_set_ = other.read_timeout_set_;
    rs485_ = other.rs485_;
    buffer_ = other.buffer_;
    position_ = other.position_;
    size_ = other.size_;
    other.handle_ = -1;
    other.position_ = other.size_ = 0;
  }
  return *this;
}

bool SerialTransport::Open(const std::string &port, uint32_t baud_rate, char parity, int data_bits, int stop_bits) {
  Close();
  // "COM10" and above can only be opened under their device name, which works for the others too
  const std::string path = port.rfind("\\\\.\\", 0) == 0 ? port : "\\\\.\\" + port;
  const HANDLE handle =
      ::CreateFileA(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
  if (handle == INVALID_HANDLE_VALUE) {
    return false;
  }
  if (!Configure(handle, baud_rate, parity, data_bits, stop_bits)) {
    (void)::CloseHandle(handle);
    return false;
  }
  handle_ = reinterpret_cast<std::intptr_t>(handle);
  read_timeout_set_ = false;
  position_ = size_ = 0;
  return true;
}

void SerialTransport::Close() noexcept {
  if (handle_ != -1) {
    (void)::CloseHandle(ToHandle(handle_));
    handle_ = -1;
  }
  rs485_ = Rs485Settings{};
  position_ = size_ = 0;
}

bool SerialTransport::SetRs485(const Rs485Settings &settings) {
  if (handle_ == -1) {
    return false;
  }
  DCB state{};
  state.DCBlength = sizeof(state);
  if (::GetCommState(ToHandle(handle_), &state) == 0) {
    return false;
  }
  switch (settings.mode) {
    case Rs485Mode::kDriver:
      // The driver raises RTS while it has bytes to send: that way round only, and without delays
      if (!settings.rts_high_to_send || settings.delay_before_send_ms != 0 || settings.delay_after_send_ms != 0) {
        return false;
      }
      state.fRtsControl = RTS_CONTROL_TOGGLE;
      break;
    case Rs485Mode::kRts:
      // Receiving until there is something to send
      state.fRtsControl = settings.rts_high_to_send ? RTS_CONTROL_DISABLE : RTS_CONTROL_ENABLE;
      break;
    case Rs485Mode::kOff:
      state.fRtsControl = RTS_CONTROL_ENABLE;  // as a port is when it has just been opened
      break;
  }
  if (::SetCommState(ToHandle(handle_), &state) == 0) {
    return false;
  }
  rs485_ = settings;
  return true;
}

void SerialTransport::DiscardInput() noexcept {
  if (handle_ != -1) {
    (void)::PurgeComm(ToHandle(handle_), PURGE_RXCLEAR);
  }
  position_ = size_ = 0;
}

int SerialTransport::Read(core::ByteSpan buffer, uint32_t timeout_ms) {
  if (position_ == size_) {
    if (handle_ == -1) {
      return -1;
    }
    if (!read_timeout_set_ || read_timeout_ms_ != timeout_ms) {
      // With these values ReadFile() returns what has arrived at once, and otherwise waits for the first byte for
      // at most the constant: the same contract as ByteTransport::Read(). All zero but the interval: never wait.
      COMMTIMEOUTS timeouts{};
      timeouts.ReadIntervalTimeout = MAXDWORD;
      if (timeout_ms != 0) {
        timeouts.ReadTotalTimeoutMultiplier = MAXDWORD;
        timeouts.ReadTotalTimeoutConstant = timeout_ms >= MAXDWORD ? MAXDWORD - 1 : timeout_ms;
      }
      if (::SetCommTimeouts(ToHandle(handle_), &timeouts) == 0) {
        return -1;
      }
      read_timeout_ms_ = timeout_ms;
      read_timeout_set_ = true;
    }
    DWORD count = 0;
    if (::ReadFile(ToHandle(handle_), buffer_.data(), static_cast<DWORD>(buffer_.size()), &count, nullptr) == 0) {
      return -1;  // the port has failed or is gone (an unplugged USB adapter)
    }
    position_ = 0;
    size_ = count;
  }
  const size_t count = std::min(buffer.size(), size_ - position_);
  std::copy_n(buffer_.begin() + static_cast<std::ptrdiff_t>(position_), count, buffer.begin());
  position_ += count;
  return static_cast<int>(count);
}

int SerialTransport::Write(core::ByteView data) {
  if (handle_ == -1) {
    return -1;
  }
  if (rs485_.mode == Rs485Mode::kRts) {
    RtsLine line{ToHandle(handle_)};
    return detail::SendWithDirection(line, data, rs485_);
  }
  return WriteAll(ToHandle(handle_), data);
}

bool SerialTransport::Flush() {
  return handle_ != -1 && ::FlushFileBuffers(ToHandle(handle_)) != 0;
}

}  // namespace supermb
