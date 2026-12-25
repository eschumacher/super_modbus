#include "os_socket.hpp"
#include <chrono>
#include <climits>

namespace supermb {
namespace detail {

namespace {

/** @brief What is left of a timeout that started at `start`; kWaitForever stays what it is. */
uint32_t Left(std::chrono::steady_clock::time_point start, uint32_t timeout_ms) {
  if (timeout_ms == kWaitForever || timeout_ms == 0) {
    return timeout_ms;
  }
  const auto elapsed =
      std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
  return elapsed >= static_cast<long long>(timeout_ms) ? 0 : timeout_ms - static_cast<uint32_t>(elapsed);
}

}  // namespace

#ifdef _WIN32

bool SocketsReady() {
  static const bool ready = [] {
    WSADATA data;
    return ::WSAStartup(MAKEWORD(2, 2), &data) == 0;
  }();
  return ready;
}

int WaitSocket(OsSocket socket, bool for_write, uint32_t timeout_ms) {
  const auto start = std::chrono::steady_clock::now();
  for (;;) {
    const uint32_t left = Left(start, timeout_ms);
    fd_set watched;
    FD_ZERO(&watched);
    FD_SET(socket, &watched);
    fd_set failed = watched;  // a connection that could not be made is reported here, not as writable
    timeval wait{};
    wait.tv_sec = static_cast<long>(left / 1000);
    wait.tv_usec = static_cast<long>((left % 1000) * 1000);
    const int ready = ::select(0, for_write ? nullptr : &watched, for_write ? &watched : nullptr,
                               for_write ? &failed : nullptr, left == kWaitForever ? nullptr : &wait);
    if (ready > 0) {
      return 1;
    }
    if (ready == 0) {
      return 0;
    }
    if (!IsInterrupted(LastSocketError())) {
      return -1;
    }
  }
}

#else

bool SocketsReady() {
  return true;
}

int WaitSocket(OsSocket socket, bool for_write, uint32_t timeout_ms) {
  const auto start = std::chrono::steady_clock::now();
  for (;;) {
    const uint32_t left = Left(start, timeout_ms);
    const bool whole = left == kWaitForever || left <= static_cast<uint32_t>(INT_MAX);
    pollfd watched{};
    watched.fd = socket;
    watched.events = for_write ? POLLOUT : POLLIN;
    const int ready = ::poll(&watched, 1, left == kWaitForever ? -1 : whole ? static_cast<int>(left) : INT_MAX);
    if (ready > 0) {
      return 1;
    }
    if (ready == 0 && whole && left != kWaitForever) {
      return 0;
    }
    if (ready < 0 && errno != EINTR) {
      return -1;
    }
    // Interrupted by a signal, or a wait longer than poll() can express: go on with what is left
  }
}

#endif

void PrepareSocket(OsSocket socket, bool tcp) {
#ifdef _WIN32
  u_long on = 1;
  (void)::ioctlsocket(socket, FIONBIO, &on);
#else
  const int flags = ::fcntl(socket, F_GETFL);
  if (flags >= 0) {
    (void)::fcntl(socket, F_SETFL, flags | O_NONBLOCK);
  }
#endif
  const int enable = 1;
#ifdef SO_NOSIGPIPE
  (void)::setsockopt(socket, SOL_SOCKET, SO_NOSIGPIPE, reinterpret_cast<const char *>(&enable), sizeof(enable));
#endif
  if (tcp) {
    // Requests are small and each waits for its response: do not let the system hold them back to batch them
    (void)::setsockopt(socket, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char *>(&enable), sizeof(enable));
  }
}

uint16_t LocalPort(OsSocket socket) {
  sockaddr_storage address{};
  OsSockLen size = sizeof(address);
  if (::getsockname(socket, reinterpret_cast<sockaddr *>(&address), &size) != 0) {
    return 0;
  }
  if (address.ss_family == AF_INET) {
    return ntohs(reinterpret_cast<const sockaddr_in *>(&address)->sin_port);
  }
  if (address.ss_family == AF_INET6) {
    return ntohs(reinterpret_cast<const sockaddr_in6 *>(&address)->sin6_port);
  }
  return 0;
}

Addresses::Addresses(const std::string &host, uint16_t port, int socket_type, bool passive) {
  if (!SocketsReady()) {
    return;
  }
  addrinfo hints{};
  hints.ai_family = host.empty() ? AF_INET : AF_UNSPEC;
  hints.ai_socktype = socket_type;
  hints.ai_flags = passive ? AI_PASSIVE : 0;
  const std::string service = std::to_string(port);
  if (::getaddrinfo(host.empty() ? nullptr : host.c_str(), service.c_str(), &hints, &list_) != 0) {
    list_ = nullptr;
  }
}

Addresses::~Addresses() {
  if (list_ != nullptr) {
    ::freeaddrinfo(list_);
  }
}

}  // namespace detail
}  // namespace supermb
