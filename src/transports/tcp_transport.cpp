#include "super_modbus/transports/tcp_transport.hpp"
#include <algorithm>
#include <chrono>
#include <utility>
#include "os_socket.hpp"

namespace supermb {

using detail::FromOs;
using detail::kNoOsSocket;
using detail::LastSocketError;
using detail::Native;
using detail::OsSocket;

TcpTransport::TcpTransport(SocketHandle socket)
    : socket_(socket) {
  if (socket_ != kNoSocket) {
    detail::PrepareSocket(Native(socket_), true);
  }
}

namespace {

/** @brief A socket connected to the first of the host's addresses that accepts; kNoOsSocket if none does. */
OsSocket ConnectSocket(const std::string &host, uint16_t port, uint32_t timeout_ms) {
  const detail::Addresses addresses(host, port, SOCK_STREAM, false);
  for (const addrinfo *address = addresses.First(); address != nullptr; address = address->ai_next) {
    const OsSocket socket = ::socket(address->ai_family, address->ai_socktype, address->ai_protocol);
    if (socket == kNoOsSocket) {
      continue;
    }
    // Non-blocking before connecting, so that the wait can be limited
    detail::PrepareSocket(socket, true);
    bool connected = ::connect(socket, address->ai_addr, static_cast<detail::OsSockLen>(address->ai_addrlen)) == 0;
    if (!connected && detail::IsInProgress(LastSocketError()) && detail::WaitSocket(socket, true, timeout_ms) == 1) {
      int error = 0;
      detail::OsSockLen size = sizeof(error);
      connected =
          ::getsockopt(socket, SOL_SOCKET, SO_ERROR, reinterpret_cast<char *>(&error), &size) == 0 && error == 0;
    }
    if (connected) {
      return socket;
    }
    detail::CloseOsSocket(socket);
  }
  return kNoOsSocket;
}

}  // namespace

TcpTransport TcpTransport::Connect(const std::string &host, uint16_t port, uint32_t timeout_ms) {
  TcpTransport transport;
  transport.host_ = host;
  transport.port_ = port;
  transport.connect_timeout_ms_ = timeout_ms;
  (void)transport.Reconnect();
  return transport;
}

bool TcpTransport::Reconnect() {
  if (host_.empty()) {
    return false;  // made from a socket: there is nowhere to connect to
  }
  Close();
  position_ = size_ = 0;  // what the old connection delivered is no part of the new one
  attempted_ = true;
  last_attempt_ = std::chrono::steady_clock::now();
  const OsSocket socket = ConnectSocket(host_, port_, connect_timeout_ms_);
  if (socket == kNoOsSocket) {
    return false;
  }
  socket_ = FromOs(socket);
  attempted_ = false;
  ++connects_;
  if (keepalive_idle_s_ != 0) {
    (void)detail::SetKeepAlive(socket, keepalive_idle_s_, keepalive_interval_s_, keepalive_probes_);
  }
  return true;
}

bool TcpTransport::SetKeepAlive(uint32_t idle_s, uint32_t interval_s, uint32_t probes) {
  keepalive_idle_s_ = idle_s;
  keepalive_interval_s_ = interval_s;
  keepalive_probes_ = probes;
  return socket_ == kNoSocket || detail::SetKeepAlive(Native(socket_), idle_s, interval_s, probes);
}

TcpTransport::~TcpTransport() {
  Close();
}

void TcpTransport::MoveFrom(TcpTransport &other) noexcept {
  socket_ = other.socket_;
  write_timeout_ms_ = other.write_timeout_ms_;
  host_ = std::move(other.host_);
  port_ = other.port_;
  connect_timeout_ms_ = other.connect_timeout_ms_;
  connects_ = other.connects_;
  auto_reconnect_ = other.auto_reconnect_;
  attempted_ = other.attempted_;
  retry_interval_ms_ = other.retry_interval_ms_;
  last_attempt_ = other.last_attempt_;
  keepalive_idle_s_ = other.keepalive_idle_s_;
  keepalive_interval_s_ = other.keepalive_interval_s_;
  keepalive_probes_ = other.keepalive_probes_;
  buffer_ = other.buffer_;
  position_ = other.position_;
  size_ = other.size_;
  other.socket_ = kNoSocket;
  other.host_.clear();  // the connection and where it leads have moved: the other transport is a closed one
  other.position_ = other.size_ = 0;
}

TcpTransport::TcpTransport(TcpTransport &&other) noexcept {
  MoveFrom(other);
}

TcpTransport &TcpTransport::operator=(TcpTransport &&other) noexcept {
  if (this != &other) {
    Close();
    MoveFrom(other);
  }
  return *this;
}

void TcpTransport::Close() noexcept {
  if (socket_ != kNoSocket) {
    detail::CloseOsSocket(Native(socket_));
    socket_ = kNoSocket;
  }
}

int TcpTransport::Read(core::ByteSpan buffer, uint32_t timeout_ms) {
  if (position_ == size_) {
    if (socket_ == kNoSocket) {
      return -1;
    }
    // Wait first, unless told not to wait: after a request, the response is normally not there yet
    if (timeout_ms != 0) {
      const int ready = detail::WaitSocket(Native(socket_), false, timeout_ms);
      if (ready == 0) {
        return 0;
      }
      if (ready < 0) {
        Close();
        return -1;
      }
    }
    for (;;) {
      const auto count = ::recv(Native(socket_), reinterpret_cast<char *>(buffer_.data()),
                                static_cast<detail::OsSize>(buffer_.size()), 0);
      if (count > 0) {
        position_ = 0;
        size_ = static_cast<size_t>(count);
        break;
      }
      const int error = LastSocketError();
      if (count < 0 && detail::IsInterrupted(error)) {
        continue;
      }
      if (count < 0 && detail::IsWouldBlock(error)) {
        return 0;
      }
      Close();  // an error, or the other side has closed the connection
      return -1;
    }
  }
  const size_t count = std::min(buffer.size(), size_ - position_);
  std::copy_n(buffer_.begin() + static_cast<std::ptrdiff_t>(position_), count, buffer.begin());
  position_ += count;
  return static_cast<int>(count);
}

int TcpTransport::Write(core::ByteView data) {
  if (socket_ == kNoSocket) {
    // With automatic reconnection: once at once, then no more often than asked, and never by waiting
    const bool due = !attempted_ ||
                     std::chrono::steady_clock::now() - last_attempt_ >= std::chrono::milliseconds(retry_interval_ms_);
    if (!auto_reconnect_ || !due || !Reconnect()) {
      return -1;
    }
  }
  size_t sent = 0;
  while (sent < data.size()) {
    const auto count = ::send(Native(socket_), reinterpret_cast<const char *>(data.data()) + sent,
                              static_cast<detail::OsSize>(data.size() - sent), detail::kSendFlags);
    if (count > 0) {
      sent += static_cast<size_t>(count);
      continue;
    }
    const int error = LastSocketError();
    if (detail::IsInterrupted(error)) {
      continue;
    }
    // The peer is not reading as fast as this is written: give it time, but not for ever
    if (detail::IsWouldBlock(error) && detail::WaitSocket(Native(socket_), true, write_timeout_ms_) == 1) {
      continue;
    }
    Close();  // part of a frame may be on its way; nothing sensible can follow it on this connection
    return -1;
  }
  return static_cast<int>(sent);
}

// ---------------------------------------------------------------------------------------------------------------------

TcpListener::TcpListener(const std::string &bind_address, uint16_t port, int backlog) {
  const detail::Addresses addresses(bind_address, port, SOCK_STREAM, true);
  for (const addrinfo *address = addresses.First(); address != nullptr; address = address->ai_next) {
    const OsSocket socket = ::socket(address->ai_family, address->ai_socktype, address->ai_protocol);
    if (socket == kNoOsSocket) {
      continue;
    }
#ifndef _WIN32
    // Lets a restarted server take its port back at once. Not on Windows, where the option of this name lets a
    // second program take a port that is in use.
    const int enable = 1;
    (void)::setsockopt(socket, SOL_SOCKET, SO_REUSEADDR, &enable, sizeof(enable));
#endif
    if (::bind(socket, address->ai_addr, static_cast<detail::OsSockLen>(address->ai_addrlen)) == 0 &&
        ::listen(socket, backlog) == 0) {
      detail::PrepareSocket(socket, false);  // non-blocking: a client that has gone again must not hold up Accept()
      socket_ = FromOs(socket);
      port_ = detail::LocalPort(socket);
      return;
    }
    detail::CloseOsSocket(socket);
  }
}

TcpListener::~TcpListener() {
  Close();
}

TcpListener::TcpListener(TcpListener &&other) noexcept
    : socket_(other.socket_),
      port_(other.port_) {
  other.socket_ = kNoSocket;
  other.port_ = 0;
}

TcpListener &TcpListener::operator=(TcpListener &&other) noexcept {
  if (this != &other) {
    Close();
    socket_ = other.socket_;
    port_ = other.port_;
    other.socket_ = kNoSocket;
    other.port_ = 0;
  }
  return *this;
}

void TcpListener::Close() noexcept {
  if (socket_ != kNoSocket) {
    detail::CloseOsSocket(Native(socket_));
    socket_ = kNoSocket;
    port_ = 0;
  }
}

TcpTransport TcpListener::Accept(uint32_t timeout_ms) {
  if (socket_ == kNoSocket) {
    return TcpTransport();
  }
  if (timeout_ms != 0 && detail::WaitSocket(Native(socket_), false, timeout_ms) != 1) {
    return TcpTransport();
  }
  const OsSocket client = ::accept(Native(socket_), nullptr, nullptr);
  return client == kNoOsSocket ? TcpTransport() : TcpTransport(FromOs(client));
}

}  // namespace supermb
