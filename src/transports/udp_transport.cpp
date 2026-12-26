#include "super_modbus/transports/udp_transport.hpp"
#include <algorithm>
#include <cstring>
#include <utility>
#include "os_socket.hpp"

namespace supermb {

using detail::FromOs;
using detail::kNoOsSocket;
using detail::LastSocketError;
using detail::Native;
using detail::OsSocket;

UdpTransport UdpTransport::Connect(const std::string &host, uint16_t port) {
  UdpTransport transport;
  const detail::Addresses addresses(host, port, SOCK_DGRAM, false);
  for (const addrinfo *address = addresses.First(); address != nullptr; address = address->ai_next) {
    const OsSocket socket = ::socket(address->ai_family, address->ai_socktype, address->ai_protocol);
    if (socket == kNoOsSocket) {
      continue;
    }
    // Connecting restricts the socket to datagrams from this peer
    if (::connect(socket, address->ai_addr, static_cast<detail::OsSockLen>(address->ai_addrlen)) == 0) {
      detail::PrepareSocket(socket, false);
      transport.socket_ = FromOs(socket);
      transport.port_ = detail::LocalPort(socket);
      transport.connected_ = true;
      break;
    }
    detail::CloseOsSocket(socket);
  }
  return transport;
}

UdpTransport UdpTransport::Bind(const std::string &bind_address, uint16_t port) {
  UdpTransport transport;
  const detail::Addresses addresses(bind_address, port, SOCK_DGRAM, true);
  for (const addrinfo *address = addresses.First(); address != nullptr; address = address->ai_next) {
    const OsSocket socket = ::socket(address->ai_family, address->ai_socktype, address->ai_protocol);
    if (socket == kNoOsSocket) {
      continue;
    }
    if (::bind(socket, address->ai_addr, static_cast<detail::OsSockLen>(address->ai_addrlen)) == 0) {
      detail::PrepareSocket(socket, false);
      transport.socket_ = FromOs(socket);
      transport.port_ = detail::LocalPort(socket);
      break;
    }
    detail::CloseOsSocket(socket);
  }
  return transport;
}

UdpTransport::~UdpTransport() {
  Close();
}

UdpTransport::UdpTransport(UdpTransport &&other) noexcept
    : socket_(other.socket_),
      port_(other.port_),
      connected_(other.connected_),
      peer_(other.peer_),
      peer_size_(other.peer_size_),
      datagram_(other.datagram_),
      position_(other.position_),
      size_(other.size_) {
  other.socket_ = kNoSocket;
  other.port_ = 0;
  other.position_ = other.size_ = other.peer_size_ = 0;
}

UdpTransport &UdpTransport::operator=(UdpTransport &&other) noexcept {
  if (this != &other) {
    Close();
    socket_ = other.socket_;
    port_ = other.port_;
    connected_ = other.connected_;
    peer_ = other.peer_;
    peer_size_ = other.peer_size_;
    datagram_ = other.datagram_;
    position_ = other.position_;
    size_ = other.size_;
    other.socket_ = kNoSocket;
    other.port_ = 0;
    other.position_ = other.size_ = other.peer_size_ = 0;
  }
  return *this;
}

void UdpTransport::Close() noexcept {
  if (socket_ != kNoSocket) {
    detail::CloseOsSocket(Native(socket_));
    socket_ = kNoSocket;
    port_ = 0;
  }
}

int UdpTransport::Read(core::ByteSpan buffer, uint32_t timeout_ms) {
  if (position_ == size_) {
    if (socket_ == kNoSocket) {
      return -1;
    }
    if (timeout_ms != 0) {
      const int ready = detail::WaitSocket(Native(socket_), false, timeout_ms);
      if (ready <= 0) {
        return ready;
      }
    }
    sockaddr_storage sender{};
    detail::OsSockLen sender_size = sizeof(sender);
    static_assert(sizeof(sender) <= sizeof(peer_), "peer_ has to hold any socket address");
    auto count = ::recvfrom(Native(socket_), reinterpret_cast<char *>(datagram_.data()),
                            static_cast<detail::OsSize>(datagram_.size()), 0, reinterpret_cast<sockaddr *>(&sender),
                            &sender_size);
    if (count < 0) {
      const int error = LastSocketError();
      if (detail::IsTruncated(error)) {
        count = static_cast<decltype(count)>(datagram_.size());  // too long to be Modbus; what fits says so
      } else if (detail::IsWouldBlock(error) || detail::IsInterrupted(error) || detail::IsRefused(error)) {
        return 0;  // nothing has arrived. "Refused" is news of an earlier datagram that nobody received.
      } else {
        return -1;
      }
    }
    if (!connected_ && sender_size > 0) {
      peer_size_ = std::min(static_cast<size_t>(sender_size), peer_.size());
      std::memcpy(peer_.data(), &sender, peer_size_);
    }
    position_ = 0;
    size_ = static_cast<size_t>(count);
  }
  const size_t count = std::min(buffer.size(), size_ - position_);
  std::copy_n(datagram_.begin() + static_cast<std::ptrdiff_t>(position_), count, buffer.begin());
  position_ += count;
  return static_cast<int>(count);
}

int UdpTransport::Write(core::ByteView data) {
  if (socket_ == kNoSocket || (!connected_ && peer_size_ == 0)) {
    return -1;
  }
  position_ = size_ = 0;  // whatever is left of the datagram that was being read has nothing to do with what follows
  sockaddr_storage peer{};
  std::memcpy(&peer, peer_.data(), std::min(peer_size_, sizeof(peer)));
  for (int attempt = 0; attempt < 2; ++attempt) {
    const auto count =
        connected_ ? ::send(Native(socket_), reinterpret_cast<const char *>(data.data()),
                            static_cast<detail::OsSize>(data.size()), detail::kSendFlags)
                   : ::sendto(Native(socket_), reinterpret_cast<const char *>(data.data()),
                              static_cast<detail::OsSize>(data.size()), detail::kSendFlags,
                              reinterpret_cast<const sockaddr *>(&peer), static_cast<detail::OsSockLen>(peer_size_));
    if (count >= 0) {
      return static_cast<int>(count);
    }
    const int error = LastSocketError();
    if (detail::IsRefused(error) || detail::IsInterrupted(error)) {
      continue;  // news of an earlier datagram, or a signal: this one has not been sent yet
    }
    if (!detail::IsWouldBlock(error) || detail::WaitSocket(Native(socket_), true, 1000) != 1) {
      break;
    }
  }
  return -1;
}

}  // namespace supermb
