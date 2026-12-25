/**
 * @file udp_transport.hpp
 * @brief UDP transport for Modbus UDP (MBAP over UDP)
 *
 * Modbus UDP uses the same MBAP/PDU format as Modbus TCP. Use TcpMaster/TcpSlave
 * with a UDP-based ByteTransport. This header provides a reference implementation
 * for UDP client mode.
 *
 * Usage:
 *   UdpClientTransport transport("127.0.0.1", 502);
 *   TcpMaster master(transport);  // Same API as Modbus TCP
 *   auto regs = master.ReadHoldingRegisters(1, 0, 10);
 *
 * Note: Modbus UDP is connectionless; implement timeouts and retries as needed.
 */

#pragma once

#include "super_modbus/transport/byte_reader.hpp"
#include "super_modbus/transport/byte_writer.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

#ifdef __linux__
#include <arpa/inet.h>
#include <cerrno>
#include <sys/socket.h>
#include <unistd.h>
#include <cstring>
#endif

namespace supermb {

/**
 * @brief ByteTransport over UDP (client - sends to and receives from fixed peer)
 *
 * For Modbus UDP: Use with TcpMaster. Same MBAP frame format as Modbus TCP.
 */
class UdpClientTransport : public ByteTransport {
 public:
  UdpClientTransport(const std::string &host, uint16_t port) {
#ifdef __linux__
    fd_ = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (fd_ >= 0) {
      struct sockaddr_in peer {};
      peer.sin_family = AF_INET;
      peer.sin_port = htons(port);
      // Connecting restricts the socket to datagrams from this peer
      if (::inet_pton(AF_INET, host.c_str(), &peer.sin_addr) != 1 ||
          ::connect(fd_, reinterpret_cast<const struct sockaddr *>(&peer), sizeof(peer)) != 0) {
        ::close(fd_);
        fd_ = -1;
      }
    }
#endif
  }

  ~UdpClientTransport() override {
#ifdef __linux__
    if (fd_ >= 0) {
      ::close(fd_);
      fd_ = -1;
    }
#endif
  }

  int Read(std::span<uint8_t> buffer) override {
#ifdef __linux__
    if (fd_ < 0) {
      return -1;
    }
    // The library reads a frame in pieces, but recv() discards whatever part of a datagram does not fit
    if (position_ == size_) {
      const ssize_t n = ::recv(fd_, datagram_.data(), datagram_.size(), 0);
      if (n < 0) {
        return -1;
      }
      position_ = 0;
      size_ = static_cast<size_t>(n);
    }
    const size_t count = std::min(buffer.size(), size_ - position_);
    std::copy_n(datagram_.begin() + static_cast<std::ptrdiff_t>(position_), count, buffer.begin());
    position_ += count;
    return static_cast<int>(count);
#else
    (void)buffer;
    return -1;
#endif
  }

  int Write(std::span<const uint8_t> data) override {
#ifdef __linux__
    if (fd_ < 0) {
      return -1;
    }
    position_ = size_ = 0;  // whatever is left of an earlier datagram does not answer this request
    const ssize_t n = ::send(fd_, data.data(), data.size(), 0);
    return (n < 0) ? -1 : static_cast<int>(n);
#else
    (void)data;
    return -1;
#endif
  }

  bool Flush() override { return true; }

  bool HasData() const override {
#ifdef __linux__
    if (position_ < size_) return true;
    if (fd_ < 0) return false;
    fd_set fds;
    FD_ZERO(&fds);
    FD_SET(fd_, &fds);
    struct timeval tv = {0, 0};
    return select(fd_ + 1, &fds, nullptr, nullptr, &tv) > 0;
#else
    return false;
#endif
  }

  size_t AvailableBytes() const override { return size_ - position_; }

 private:
  int fd_{-1};
  std::array<uint8_t, 512> datagram_{};
  size_t position_{0};
  size_t size_{0};
};

}  // namespace supermb
