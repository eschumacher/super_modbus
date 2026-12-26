#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include "../blocking/byte_transport.hpp"
#include "tcp_transport.hpp"

/**
 * @file udp_transport.hpp
 * @brief UDP sockets as a ByteTransport, for Linux, macOS, the BSDs and Windows. Part of `super-modbus-transports`.
 *
 * Modbus over UDP uses the frames of Modbus TCP, one frame per datagram:
 *
 *     supermb::UdpTransport transport = supermb::UdpTransport::Connect("192.168.1.20", 502);
 *     supermb::TcpMaster master(transport);
 *     master.SetRetries(2);              // UDP loses datagrams; TCP does not
 *
 *     supermb::UdpTransport server = supermb::UdpTransport::Bind("0.0.0.0", 502);
 *     while (server.IsOpen()) slave.Poll(server, 100);
 */

namespace supermb {

/**
 * @brief A UDP socket.
 *
 * The Modbus classes read a frame in pieces, and the operating system discards whatever part of a datagram a read
 * does not take. So Read() takes a whole datagram and hands it out as it is asked for. Write() sends one datagram.
 */
class UdpTransport final : public ByteTransport {
 public:
  /** @brief Not open: Read() and Write() fail. */
  UdpTransport() = default;

  /**
   * @brief For a client: datagrams go to this server, and only its datagrams are received.
   * @param host An IPv4 or IPv6 address, or a host name
   * @return The transport; IsOpen() says whether it worked. No datagram is sent, so an absent server shows only
   *         as requests that time out.
   */
  [[nodiscard]] static UdpTransport Connect(const std::string &host, uint16_t port);

  /**
   * @brief For a server: receive from anybody; Write() answers whoever sent the datagram that was read last.
   * @param bind_address "0.0.0.0" or "" for every IPv4 address, "::" for IPv6
   * @param port 0 lets the operating system choose; Port() says which
   */
  [[nodiscard]] static UdpTransport Bind(const std::string &bind_address, uint16_t port);

  ~UdpTransport() override;
  UdpTransport(const UdpTransport &) = delete;
  UdpTransport &operator=(const UdpTransport &) = delete;
  UdpTransport(UdpTransport &&other) noexcept;
  UdpTransport &operator=(UdpTransport &&other) noexcept;

  [[nodiscard]] bool IsOpen() const noexcept { return socket_ != kNoSocket; }
  void Close() noexcept;

  /** @brief The local port; 0 if closed. */
  [[nodiscard]] uint16_t Port() const noexcept { return port_; }

  /**
   * @brief The socket, for your own poll() or select(); kNoSocket if closed.
   * @note Part of a datagram can be waiting here while the socket has none: check Buffered() before you wait.
   */
  [[nodiscard]] SocketHandle Handle() const noexcept { return socket_; }

  /** @brief Bytes of the current datagram that have not yet been read. */
  [[nodiscard]] size_t Buffered() const noexcept { return size_ - position_; }

  /** @return Bytes read; 0 if no datagram arrived in time; negative if the socket failed */
  [[nodiscard]] int Read(core::ByteSpan buffer, uint32_t timeout_ms) override;
  /** @return data.size(), or negative if it could not be sent (for a server: nobody has sent anything yet) */
  [[nodiscard]] int Write(core::ByteView data) override;

 private:
  SocketHandle socket_{kNoSocket};
  uint16_t port_{0};
  bool connected_{false};
  std::array<uint8_t, 128> peer_{};  // for a server: the address the last datagram came from
  size_t peer_size_{0};
  std::array<uint8_t, 512> datagram_{};  // more than the largest Modbus frame
  size_t position_{0};
  size_t size_{0};
};

}  // namespace supermb
