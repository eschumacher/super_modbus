#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include "../blocking/byte_transport.hpp"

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
   * @return The transport; IsOpen() says whether the connection was made. Either way it remembers where to connect
   *         to, for Reconnect().
   */
  [[nodiscard]] static TcpTransport Connect(const std::string &host, uint16_t port, uint32_t timeout_ms = 5000);

  /**
   * @brief Connect again to where Connect() connected, closing the connection there is. Waits as long as Connect()
   *        was told to, and applies SetKeepAlive() to the new connection.
   * @return Whether the connection was made; false for a transport that was not made by Connect()
   */
  bool Reconnect();

  /**
   * @brief Have Write() connect again when the connection has been lost: a master on this transport then recovers
   *        by itself. Off by default.
   *
   * The request during which the connection is lost fails (a master reports kTransportError); the next one connects
   * first. That takes place inside Write() and can take as long as Connect() was told to wait. An attempt that
   * fails is not repeated for `retry_interval_ms`: requests in between fail at once, without waiting, so a caller
   * that polls quickly neither stalls nor floods a device that is restarting.
   *
   * A connection that stops answering without being closed (a pulled cable) is only lost when the operating system
   * says so, which can take minutes: see SetKeepAlive().
   */
  void SetAutoReconnect(bool enabled, uint32_t retry_interval_ms = 1000) noexcept {
    auto_reconnect_ = enabled;
    retry_interval_ms_ = retry_interval_ms;
  }

  /**
   * @brief Have the operating system find out when the other side is gone without having closed the connection: a
   *        pulled cable, a device that lost power. The connection then fails, where it would otherwise look alive
   *        for many minutes or for ever.
   *
   * After `idle_s` seconds without traffic the system probes the peer every `interval_s` seconds, and gives the
   * connection up after `probes` probes without an answer. On Linux, data that stays unacknowledged for the same
   * total time (idle_s + interval_s * probes) ends the connection too, so requests into the void are found out as
   * well; other systems apply their own limit for that. Windows before 10 (1703) always sends 10 probes.
   *
   * The setting is kept and applied to every connection this transport makes later.
   *
   * @param idle_s 0 turns keepalive off
   * @return false if the system refused; true also while not connected
   */
  bool SetKeepAlive(uint32_t idle_s = 10, uint32_t interval_s = 5, uint32_t probes = 3);

  /** @brief How many connections this transport has made: 1 after a successful Connect(), more after reconnecting. */
  [[nodiscard]] uint32_t Connects() const noexcept { return connects_; }

  ~TcpTransport() override;
  TcpTransport(const TcpTransport &) = delete;
  TcpTransport &operator=(const TcpTransport &) = delete;
  TcpTransport(TcpTransport &&other) noexcept;
  TcpTransport &operator=(TcpTransport &&other) noexcept;

  [[nodiscard]] bool IsOpen() const noexcept { return socket_ != kNoSocket; }
  /** @brief End the connection. With SetAutoReconnect() the next Write() makes a new one: turn that off to stay closed.
   */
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
  /**
   * @return data.size(), or negative if the connection failed, the peer did not take the data in time, or there is
   *         no connection (and, with SetAutoReconnect(), none could be made)
   */
  [[nodiscard]] int Write(core::ByteView data) override;

 private:
  void MoveFrom(TcpTransport &other) noexcept;

  SocketHandle socket_{kNoSocket};
  uint32_t write_timeout_ms_{5000};
  // Where Connect() connected, for Reconnect(); no host for a socket that was handed over
  std::string host_;
  uint16_t port_{0};
  uint32_t connect_timeout_ms_{5000};
  uint32_t connects_{0};
  bool auto_reconnect_{false};
  bool attempted_{false};  // a connection has been tried since the last one was made
  uint32_t retry_interval_ms_{1000};
  std::chrono::steady_clock::time_point last_attempt_;
  uint32_t keepalive_idle_s_{0};
  uint32_t keepalive_interval_s_{0};
  uint32_t keepalive_probes_{0};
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
