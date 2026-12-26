// Serial ports on Linux, macOS and the BSDs (termios).

#include <fcntl.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>
#ifdef __linux__
#include <linux/serial.h>
#endif
#ifdef __APPLE__
#include <sys/select.h>
#include <chrono>
#endif
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <iterator>
#include <thread>
#include <utility>
#include "os_socket.hpp"
#include "rs485.hpp"
#include "super_modbus/transports/serial_transport.hpp"

namespace supermb {

namespace {

/** @brief The termios name of a baud rate. @return false if this system has none for it */
bool ToSpeed(uint32_t baud_rate, speed_t &speed) {
#if defined(__APPLE__) || defined(__FreeBSD__) || defined(__NetBSD__) || defined(__OpenBSD__) || defined(__DragonFly__)
  speed = static_cast<speed_t>(baud_rate);  // on these systems a speed is the rate itself
  return baud_rate != 0;
#else
  struct Rate {
    uint32_t baud_rate;
    speed_t speed;
  };
  static const Rate kRates[] = {
      {50, B50},           {75, B75},       {110, B110},     {134, B134},     {150, B150},       {200, B200},
      {300, B300},         {600, B600},     {1200, B1200},   {1800, B1800},   {2400, B2400},     {4800, B4800},
      {9600, B9600},       {19200, B19200}, {38400, B38400}, {57600, B57600}, {115200, B115200}, {230400, B230400},
#ifdef B460800
      {460800, B460800},
#endif
#ifdef B500000
      {500000, B500000},
#endif
#ifdef B576000
      {576000, B576000},
#endif
#ifdef B921600
      {921600, B921600},
#endif
#ifdef B1000000
      {1000000, B1000000},
#endif
#ifdef B1500000
      {1500000, B1500000},
#endif
#ifdef B2000000
      {2000000, B2000000},
#endif
  };
  const Rate *rate = std::find_if(std::begin(kRates), std::end(kRates),
                                  [baud_rate](const Rate &known) { return known.baud_rate == baud_rate; });
  if (rate == std::end(kRates)) {
    return false;
  }
  speed = rate->speed;
  return true;
#endif
}

/**
 * @brief Wait until the port can be read.
 * @return 1 if it can, or has failed, which the read that follows reports; 0 if the time is up; -1 on error
 */
int WaitReadable(int fd, uint32_t timeout_ms) {
#ifdef __APPLE__
  // poll() does not support devices on macOS (its manual says so); select() does
  if (fd >= FD_SETSIZE) {
    return -1;
  }
  const auto start = std::chrono::steady_clock::now();
  for (;;) {
    uint32_t left = timeout_ms;
    if (timeout_ms != 0 && timeout_ms != kWaitForever) {
      const auto elapsed =
          std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
      left = elapsed >= static_cast<long long>(timeout_ms) ? 0 : timeout_ms - static_cast<uint32_t>(elapsed);
    }
    fd_set watched;
    FD_ZERO(&watched);
    FD_SET(fd, &watched);
    timeval wait{};
    wait.tv_sec = static_cast<time_t>(left / 1000);
    wait.tv_usec = static_cast<suseconds_t>((left % 1000) * 1000);
    const int ready = ::select(fd + 1, &watched, nullptr, nullptr, left == kWaitForever ? nullptr : &wait);
    if (ready >= 0) {
      return ready > 0 ? 1 : 0;
    }
    if (errno != EINTR) {
      return -1;
    }
  }
#else
  return detail::WaitSocket(fd, false, timeout_ms);
#endif
}

bool Configure(int fd, uint32_t baud_rate, char parity, int data_bits, int stop_bits) {
  struct termios tty{};
  speed_t speed = 0;
  if (!ToSpeed(baud_rate, speed) || ::tcgetattr(fd, &tty) != 0 || ::cfsetispeed(&tty, speed) != 0 ||
      ::cfsetospeed(&tty, speed) != 0) {
    return false;
  }

  // Raw: every byte arrives as it was sent, and nothing is echoed, translated or taken as a signal
  tty.c_iflag &=
      ~static_cast<tcflag_t>(IGNBRK | BRKINT | PARMRK | ISTRIP | INLCR | IGNCR | ICRNL | IXON | IXOFF | IXANY | INPCK);
  tty.c_oflag &= ~static_cast<tcflag_t>(OPOST);
  tty.c_lflag &= ~static_cast<tcflag_t>(ECHO | ECHONL | ICANON | ISIG | IEXTEN);
  tty.c_cflag &= ~static_cast<tcflag_t>(CSIZE | PARENB | PARODD | CSTOPB | CRTSCTS);
  tty.c_cflag |= static_cast<tcflag_t>(CLOCAL | CREAD);  // no modem lines; receive

  switch (data_bits) {
    case 5:
      tty.c_cflag |= CS5;
      break;
    case 6:
      tty.c_cflag |= CS6;
      break;
    case 7:
      tty.c_cflag |= CS7;
      break;
    case 8:
      tty.c_cflag |= CS8;
      break;
    default:
      return false;
  }
  switch (parity) {
    case 'E':
    case 'e':
      tty.c_cflag |= PARENB;
      break;
    case 'O':
    case 'o':
      tty.c_cflag |= PARENB | PARODD;
      break;
    case 'N':
    case 'n':
      break;
    default:
      return false;
  }
  if (stop_bits == 2) {
    tty.c_cflag |= CSTOPB;
  } else if (stop_bits != 1) {
    return false;
  }

  // read() returns what is there and never waits: the waiting is done by poll(), which can be limited
  tty.c_cc[VMIN] = 0;
  tty.c_cc[VTIME] = 0;
  return ::tcsetattr(fd, TCSANOW, &tty) == 0;
}

int WriteAll(int fd, core::ByteView data) {
  size_t written = 0;
  while (written < data.size()) {
    const ssize_t count = ::write(fd, data.data() + written, data.size() - written);
    if (count < 0 && errno == EINTR) {
      continue;
    }
    if (count <= 0) {
      return -1;
    }
    written += static_cast<size_t>(count);
  }
  return static_cast<int>(written);
}

/** @brief Wait until everything written has been transmitted. */
bool Drain(int fd) {
  for (;;) {
    if (::tcdrain(fd) == 0) {
      return true;
    }
    if (errno != EINTR) {
      return false;
    }
  }
}

bool SetRts(int fd, bool high) {
  int line = TIOCM_RTS;
  return ::ioctl(fd, high ? TIOCMBIS : TIOCMBIC, &line) == 0;
}

/** @brief The port, as the RS-485 sequence needs it. */
struct RtsLine {
  int fd;

  bool SetRts(bool high) const { return supermb::SetRts(fd, high); }
  static void Wait(uint32_t ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
  int Write(core::ByteView data) const { return WriteAll(fd, data); }
  bool Drain() const { return supermb::Drain(fd); }
};

/** @brief Turn the serial driver's own RS-485 mode on or off. @return false if the driver has none */
bool SetDriverRs485(int fd, const Rs485Settings &settings, bool on) {
#if defined(__linux__) && defined(TIOCSRS485)
  serial_rs485 config{};
  if (::ioctl(fd, TIOCGRS485, &config) != 0) {
    return false;
  }
  if (on) {
    config.flags |= SER_RS485_ENABLED;
    config.flags &= ~static_cast<__u32>(SER_RS485_RTS_ON_SEND | SER_RS485_RTS_AFTER_SEND);
    config.flags |= settings.rts_high_to_send ? SER_RS485_RTS_ON_SEND : SER_RS485_RTS_AFTER_SEND;
    config.delay_rts_before_send = settings.delay_before_send_ms;
    config.delay_rts_after_send = settings.delay_after_send_ms;
  } else {
    config.flags &= ~static_cast<__u32>(SER_RS485_ENABLED);
  }
  if (::ioctl(fd, TIOCSRS485, &config) != 0) {
    return false;
  }
  // A driver may accept the call and leave the mode off: ask what it did
  serial_rs485 applied{};
  return ::ioctl(fd, TIOCGRS485, &applied) == 0 && ((applied.flags & SER_RS485_ENABLED) != 0) == on;
#else
  (void)fd;
  (void)settings;
  return !on;  // nothing to turn off, and nothing that could be turned on
#endif
}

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
      read_timeout_ms_(other.read_timeout_ms_),  // these two are only used on Windows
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
  // Non-blocking while opening, so that a port without a carrier signal does not hang here
  const int fd = ::open(port.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
  if (fd < 0) {
    return false;
  }
  if (!Configure(fd, baud_rate, parity, data_bits, stop_bits)) {
    (void)::close(fd);
    return false;
  }
  // Blocking from here on, so that a write waits for room in the output queue instead of failing
  const int flags = ::fcntl(fd, F_GETFL);
  if (flags >= 0) {
    (void)::fcntl(fd, F_SETFL, flags & ~O_NONBLOCK);
  }
  handle_ = fd;
  position_ = size_ = 0;
  return true;
}

void SerialTransport::Close() noexcept {
  if (handle_ != -1) {
    (void)::close(static_cast<int>(handle_));
    handle_ = -1;
  }
  rs485_ = Rs485Settings{};
  position_ = size_ = 0;
}

bool SerialTransport::SetRs485(const Rs485Settings &settings) {
  if (handle_ == -1) {
    return false;
  }
  const int fd = static_cast<int>(handle_);
  switch (settings.mode) {
    case Rs485Mode::kDriver:
      if (!SetDriverRs485(fd, settings, true)) {
        return false;
      }
      break;
    case Rs485Mode::kRts:
      // Receiving until there is something to send; a port without an RTS line refuses this
      if (!SetRts(fd, !settings.rts_high_to_send)) {
        return false;
      }
      break;
    case Rs485Mode::kOff:
      if (rs485_.mode == Rs485Mode::kRts) {
        (void)SetRts(fd, true);  // as a port is when it has just been opened
      }
      break;
  }
  if (rs485_.mode == Rs485Mode::kDriver && settings.mode != Rs485Mode::kDriver) {
    (void)SetDriverRs485(fd, settings, false);
  }
  rs485_ = settings;
  return true;
}

void SerialTransport::DiscardInput() noexcept {
  if (handle_ != -1) {
    (void)::tcflush(static_cast<int>(handle_), TCIFLUSH);
  }
  position_ = size_ = 0;
}

int SerialTransport::Read(core::ByteSpan buffer, uint32_t timeout_ms) {
  if (position_ == size_) {
    if (handle_ == -1) {
      return -1;
    }
    const int fd = static_cast<int>(handle_);
    // Also when not waiting: only poll() can tell "nothing has arrived" from "the port is gone"
    const int ready = WaitReadable(fd, timeout_ms);
    if (ready <= 0) {
      return ready;
    }
    const ssize_t count = ::read(fd, buffer_.data(), buffer_.size());
    if (count < 0) {
      return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR ? 0 : -1;
    }
    if (count == 0) {
      return -1;  // readable with nothing to read: the device has gone (an unplugged USB adapter, a closed pty)
    }
    position_ = 0;
    size_ = static_cast<size_t>(count);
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
  const int fd = static_cast<int>(handle_);
  if (rs485_.mode == Rs485Mode::kRts) {
    RtsLine line{fd};
    return detail::SendWithDirection(line, data, rs485_);
  }
  return WriteAll(fd, data);
}

bool SerialTransport::Flush() {
  return handle_ != -1 && Drain(static_cast<int>(handle_));
}

}  // namespace supermb
