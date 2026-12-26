#pragma once

// Internal: the few things that differ between BSD sockets and Winsock.

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <mstcpip.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#if __has_include(<poll.h>)
#include <poll.h>
#else
#include <sys/poll.h>  // ESP-IDF
#endif
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>
#include <cerrno>
#endif

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include "super_modbus/transports/tcp_transport.hpp"

namespace supermb {
namespace detail {

#ifdef _WIN32

using OsSocket = SOCKET;
using OsSockLen = int;
using OsSize = int;  // what send() and recv() take and return
constexpr OsSocket kNoOsSocket = INVALID_SOCKET;
constexpr int kSendFlags = 0;

inline void CloseOsSocket(OsSocket socket) {
  (void)::closesocket(socket);
}
inline int LastSocketError() {
  return ::WSAGetLastError();
}
inline bool IsWouldBlock(int error) {
  return error == WSAEWOULDBLOCK;
}
inline bool IsInProgress(int error) {
  return error == WSAEWOULDBLOCK || error == WSAEINPROGRESS;
}
inline bool IsInterrupted(int error) {
  return error == WSAEINTR;
}
/** @brief A datagram was longer than the buffer; Winsock reports that as an error, after filling the buffer. */
inline bool IsTruncated(int error) {
  return error == WSAEMSGSIZE;
}
/** @brief An earlier datagram could not be delivered (nobody listens on that port). */
inline bool IsRefused(int error) {
  return error == WSAECONNRESET || error == WSAECONNREFUSED || error == WSAENETRESET;
}

#else

using OsSocket = int;
using OsSockLen = socklen_t;
using OsSize = ssize_t;
constexpr OsSocket kNoOsSocket = -1;
#ifdef MSG_NOSIGNAL
constexpr int kSendFlags = MSG_NOSIGNAL;  // a closed connection is an error to return, not a signal
#else
constexpr int kSendFlags = 0;  // macOS and the BSDs: SO_NOSIGPIPE, set by PrepareSocket()
#endif

inline void CloseOsSocket(OsSocket socket) {
  (void)::close(socket);
}
inline int LastSocketError() {
  return errno;
}
inline bool IsWouldBlock(int error) {
  return error == EAGAIN || error == EWOULDBLOCK;
}
inline bool IsInProgress(int error) {
  return error == EINPROGRESS || error == EINTR;
}
inline bool IsInterrupted(int error) {
  return error == EINTR;
}
inline bool IsTruncated(int /*error*/) {
  return false;  // recv() returns what fits
}
inline bool IsRefused(int error) {
  return error == ECONNREFUSED;
}

#endif

#ifdef _WIN32
using OsPollFd = WSAPOLLFD;
constexpr short kPollRead = POLLRDNORM;
constexpr short kPollWrite = POLLWRNORM;
/** @brief Wait for any of several sockets, as poll() does: -1 waits without limit. */
inline int PollSockets(OsPollFd *watched, size_t count, int timeout_ms) {
  return ::WSAPoll(watched, static_cast<ULONG>(count), timeout_ms);
}
#else
using OsPollFd = pollfd;
constexpr short kPollRead = POLLIN;
constexpr short kPollWrite = POLLOUT;
/** @brief Wait for any of several sockets, as poll() does: -1 waits without limit. */
inline int PollSockets(OsPollFd *watched, size_t count, int timeout_ms) {
  return ::poll(watched, static_cast<nfds_t>(count), timeout_ms);
}
#endif

inline OsSocket Native(SocketHandle handle) {
  return static_cast<OsSocket>(handle);
}
inline SocketHandle FromOs(OsSocket socket) {
  return static_cast<SocketHandle>(socket);
}

/** @brief Start the socket library of the operating system, once. @return false if there is none to use */
bool SocketsReady();

/**
 * @brief Wait until a socket (on POSIX systems: any file descriptor) can be read or written.
 * @param timeout_ms As for ByteTransport::Read(): 0 does not wait, kWaitForever has no limit
 * @return 1 if it is ready, or has failed, which the next call on it reports; 0 if the time is up; -1 if the wait
 *         itself failed
 */
int WaitSocket(OsSocket socket, bool for_write, uint32_t timeout_ms);

/** @brief Non-blocking, no SIGPIPE and, for TCP, no delay to batch small writes. */
void PrepareSocket(OsSocket socket, bool tcp);

/** @brief The port a socket is bound to; 0 if it cannot be told. */
uint16_t LocalPort(OsSocket socket);

/**
 * @brief An address as text ("192.168.1.20", "fe80::1%eth0") and its port, without asking any name server.
 * @return false if it cannot be told
 */
bool NumericAddress(const sockaddr_storage &address, OsSockLen size, std::string &host, uint16_t &port);

/**
 * @brief Turn TCP keepalive on (idle_s > 0) or off, as TcpTransport::SetKeepAlive() describes.
 * @return false if the system refused what every system has to support
 */
bool SetKeepAlive(OsSocket socket, uint32_t idle_s, uint32_t interval_s, uint32_t probes);

/** @brief The addresses a host and port stand for; freed with the object. */
class Addresses {
 public:
  /** @param passive For a socket to bind: an empty host then means every IPv4 address */
  Addresses(const std::string &host, uint16_t port, int socket_type, bool passive);
  ~Addresses();
  Addresses(const Addresses &) = delete;
  Addresses &operator=(const Addresses &) = delete;

  /** @brief The first address, or nullptr; follow ai_next for the others. */
  const addrinfo *First() const { return list_; }

 private:
  addrinfo *list_{nullptr};
};

/**
 * @brief What lets another thread, or a signal handler, end a server's wait for its sockets: a UDP socket on the
 *        loopback address, connected to itself, that the server watches along with the others.
 *
 * Every system the transports run on has that, unlike pipes or event objects that could be waited for together with
 * sockets, and nobody else can write to it.
 */
class WakeSocket {
 public:
  WakeSocket() = default;
  ~WakeSocket() { Close(); }
  WakeSocket(const WakeSocket &) = delete;
  WakeSocket &operator=(const WakeSocket &) = delete;

  /** @brief Open it, if the system lets a socket be connected to itself. Only while it is closed. */
  void Open();

  /**
   * @brief Give the socket back to the system, without a Wake() in another thread ever using it afterwards.
   *
   * The number the system gave the socket goes to the next thing the program opens, and a Wake() that still held it
   * would write into that. So Wake() says that it is at work before it looks whether the socket is closed, and this
   * says that the socket is closed before it looks whether a Wake() is at work: whichever comes second sees the
   * other. No lock, because Wake() may be a signal handler that interrupted this very function.
   */
  void Close();

  /**
   * @brief Make the socket readable, which ends a wait that watches it. Does nothing but what a signal handler may.
   * @return false if there is no socket, or the system did not take the datagram
   */
  bool Wake() noexcept;

  [[nodiscard]] bool IsOpen() const noexcept { return socket_.load() != kNoOsSocket; }

  /** @brief The socket to watch for reading; kNoOsSocket if there is none. For the thread that opened it. */
  [[nodiscard]] OsSocket Handle() const noexcept { return socket_.load(std::memory_order_relaxed); }

  /** @brief Take what Wake() sent, once the socket is readable. For the thread that opened it. */
  void Drain() noexcept;

 private:
  std::atomic<OsSocket> socket_{kNoOsSocket};
  std::atomic<bool> pending_{false};  // so that many calls of Wake() cost one datagram
  std::atomic<bool> closed_{true};    // from here on Wake() leaves the socket alone
  std::atomic<int> wakers_{0};        // calls of Wake() that may be using the socket right now
};

}  // namespace detail
}  // namespace supermb
