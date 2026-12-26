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

}  // namespace detail
}  // namespace supermb
