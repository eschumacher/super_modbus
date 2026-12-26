#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include "byte_transport.hpp"

/**
 * @file tcp_transport.hpp
 * @brief TCP sockets as a ByteTransport, for Linux, macOS, the BSDs and Windows.
 *
 * Part of the library `super-modbus-transports`, which is separate from the Modbus classes so that those stay free
 * of any operating system.
 *
 *     // Client
 *     supermb::TcpTransport transport = supermb::TcpTransport::Connect("192.168.1.20", 502);
 *     supermb::TcpMaster master(transport);
 *
 *     // Server
 *     supermb::TcpListener listener("0.0.0.0", 502);
 *     supermb::TcpTransport client = listener.Accept();
 *     while (client.IsOpen()) slave.Poll(client, 100);
 */

namespace supermb {

/** @brief A socket of the operating system: a file descriptor on POSIX systems, a SOCKET on Windows. */
using SocketHandle = std::intptr_t;
constexpr SocketHandle kNoSocket = -1;

/**
 * @brief A connected TCP socket.
 *
 * Read() waits in the operating system, for at most the time it is given, and returns as soon as bytes arrive. It
 * takes everything that has arrived in one call and hands it out as it is asked for, so reading a frame in pieces,
 * as the Modbus classes do, costs one system call and not one per piece.
 *
 * One thread at a time, like the masters and slaves that use it.
 */
class TcpTransport final : public ByteTransport {
 public:
  /** @brief Not connected: IsOpen() is false, and Read() and Write() fail. */
  TcpTransport() = default;

  /**
   * @brief Take over a connected socket, from accept(), socketpair() or your own connect(). It is closed with the
   *        transport, and set to non-blocking mode.
   */
  explicit TcpTransport(SocketHandle socket);

  /**
   * @brief Connect to a server.
   * @param host An IPv4 or IPv6 address, or a host name
   * @param timeout_ms How long to wait for the connection; kWaitForever leaves it to the operating system
   * @return The transport; IsOpen() says whether the connection was made
   */
  [[nodiscard]] static TcpTransport Connect(const std::string &host, uint16_t port, uint32_t timeout_ms = 5000);

  ~TcpTransport() override;
  TcpTransport(const TcpTransport &) = delete;
  TcpTransport &operator=(const TcpTransport &) = delete;
  TcpTransport(TcpTransport &&other) noexcept;
  TcpTransport &operator=(TcpTransport &&other) noexcept;

  [[nodiscard]] bool IsOpen() const noexcept { return socket_ != kNoSocket; }
  void Close() noexcept;

  /**
   * @brief The socket, for your own poll() or select(); kNoSocket if closed. Still owned by the transport.
   * @note Read() takes what the socket has in one piece and hands it out as asked, so bytes can be waiting here
   *       while the socket has none: before you wait on the socket, check Buffered().
   */
  [[nodiscard]] SocketHandle Handle() const noexcept { return socket_; }

  /** @brief Bytes that have been received from the socket and not yet been read. */
  [[nodiscard]] size_t Buffered() const noexcept { return size_ - position_; }

  /** @brief How long Write() may wait for a peer that has stopped reading. Default: 5000 ms. */
  void SetWriteTimeout(uint32_t timeout_ms) noexcept { write_timeout_ms_ = timeout_ms; }

  /** @return Bytes read; 0 if none arrived in time; negative if the connection failed or the peer closed it */
  [[nodiscard]] int Read(core::ByteSpan buffer, uint32_t timeout_ms) override;
  /** @return data.size(), or negative if the connection failed or the peer did not take the data in time */
  [[nodiscard]] int Write(core::ByteView data) override;

 private:
  SocketHandle socket_{kNoSocket};
  uint32_t write_timeout_ms_{5000};
  std::array<uint8_t, 512> buffer_{};  // what has arrived and has not been asked for yet
  size_t position_{0};
  size_t size_{0};
};

/**
 * @brief A listening TCP socket.
 *
 *     supermb::TcpListener listener("0.0.0.0", 502);
 *     if (!listener.IsOpen()) { ... }       // the port is taken, or needs privileges
 *     supermb::TcpTransport client = listener.Accept();
 */
class TcpListener {
 public:
  TcpListener() = default;

  /**
   * @param bind_address The local address to listen on: "0.0.0.0" or "" for every IPv4 address, "::" for IPv6,
   *        "127.0.0.1" for this machine only
   * @param port 0 lets the operating system choose; Port() says which
   */
  TcpListener(const std::string &bind_address, uint16_t port, int backlog = 16);

  ~TcpListener();
  TcpListener(const TcpListener &) = delete;
  TcpListener &operator=(const TcpListener &) = delete;
  TcpListener(TcpListener &&other) noexcept;
  TcpListener &operator=(TcpListener &&other) noexcept;

  [[nodiscard]] bool IsOpen() const noexcept { return socket_ != kNoSocket; }
  void Close() noexcept;

  /** @brief The port being listened on; 0 if closed. */
  [[nodiscard]] uint16_t Port() const noexcept { return port_; }

  /** @brief The socket, for your own poll() or select(); kNoSocket if closed. */
  [[nodiscard]] SocketHandle Handle() const noexcept { return socket_; }

  /**
   * @brief Wait for a client.
   * @return The connection; not open if none came within timeout_ms or the listener is closed
   */
  [[nodiscard]] TcpTransport Accept(uint32_t timeout_ms = kWaitForever);

 private:
  SocketHandle socket_{kNoSocket};
  uint16_t port_{0};
};

}  // namespace supermb
