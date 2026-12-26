#include "os_socket.hpp"
#include <chrono>
#include <climits>
#include <cstdlib>
#include <thread>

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

namespace {

bool SetOption(OsSocket socket, int level, int name, int value) {
  return ::setsockopt(socket, level, name, reinterpret_cast<const char *>(&value), sizeof(value)) == 0;
}

}  // namespace

bool SetKeepAlive(OsSocket socket, uint32_t idle_s, uint32_t interval_s, uint32_t probes) {
  const bool on = idle_s != 0;
  if (!SetOption(socket, SOL_SOCKET, SO_KEEPALIVE, on ? 1 : 0)) {
    return false;
  }
  // Within what every system accepts
  const int idle = static_cast<int>(std::min<uint32_t>(idle_s, 32767));
  const int interval = static_cast<int>(std::min<uint32_t>(std::max<uint32_t>(interval_s, 1), 32767));
  const int count = static_cast<int>(std::min<uint32_t>(std::max<uint32_t>(probes, 1), 127));
  const int total_s = idle + interval * count;
#if defined(_WIN32)
  if (!on) {
    return true;
  }
  tcp_keepalive settings{};
  settings.onoff = 1;
  settings.keepalivetime = static_cast<ULONG>(idle) * 1000;
  settings.keepaliveinterval = static_cast<ULONG>(interval) * 1000;
  DWORD returned = 0;
  if (::WSAIoctl(socket, SIO_KEEPALIVE_VALS, &settings, sizeof(settings), nullptr, 0, &returned, nullptr, nullptr) !=
      0) {
    return false;
  }
#ifdef TCP_KEEPCNT
  (void)SetOption(socket, IPPROTO_TCP, TCP_KEEPCNT, count);  // Windows 10 (1703) and later; 10 probes before that
#endif
  (void)total_s;
  return true;
#else
  bool applied = true;
#ifdef TCP_USER_TIMEOUT
  // Linux: unacknowledged data ends the connection after the same time as unanswered probes; 0 is the default
  applied = SetOption(socket, IPPROTO_TCP, TCP_USER_TIMEOUT, on ? total_s * 1000 : 0);
#endif
  if (!on) {
    return applied;
  }
#if defined(TCP_KEEPIDLE)
  applied = SetOption(socket, IPPROTO_TCP, TCP_KEEPIDLE, idle) && applied;
#elif defined(TCP_KEEPALIVE)
  applied = SetOption(socket, IPPROTO_TCP, TCP_KEEPALIVE, idle) && applied;  // the name of the idle time on macOS
#endif
#ifdef TCP_KEEPINTVL
  applied = SetOption(socket, IPPROTO_TCP, TCP_KEEPINTVL, interval) && applied;
#endif
#ifdef TCP_KEEPCNT
  applied = SetOption(socket, IPPROTO_TCP, TCP_KEEPCNT, count) && applied;
#endif
#ifdef TCP_RXT_CONNDROPTIME
  (void)SetOption(socket, IPPROTO_TCP, TCP_RXT_CONNDROPTIME, total_s);  // macOS: the same for unacknowledged data
#endif
  (void)total_s;
  return applied;
#endif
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

bool NumericAddress(const sockaddr_storage &address, OsSockLen size, std::string &host, uint16_t &port) {
#ifdef NI_NUMERICHOST
  char name[NI_MAXHOST] = "";
  char service[NI_MAXSERV] = "";
  if (::getnameinfo(reinterpret_cast<const sockaddr *>(&address), size, name, sizeof(name), service, sizeof(service),
                    NI_NUMERICHOST | NI_NUMERICSERV) != 0) {
    return false;
  }
  host = name;
  port = static_cast<uint16_t>(std::strtoul(service, nullptr, 10));
  return true;
#else
  // lwIP (ESP-IDF, ...) has no getnameinfo()
  (void)size;
  if (address.ss_family == AF_INET) {
    const auto *ipv4 = reinterpret_cast<const sockaddr_in *>(&address);
    char name[16] = "";
    if (inet_ntop(AF_INET, &ipv4->sin_addr, name, sizeof(name)) == nullptr) {
      return false;
    }
    host = name;
    port = ntohs(ipv4->sin_port);
    return true;
  }
#ifdef INET6_ADDRSTRLEN
  if (address.ss_family == AF_INET6) {
    const auto *ipv6 = reinterpret_cast<const sockaddr_in6 *>(&address);
    char name[INET6_ADDRSTRLEN] = "";
    if (inet_ntop(AF_INET6, &ipv6->sin6_addr, name, sizeof(name)) == nullptr) {
      return false;
    }
    host = name;
    port = ntohs(ipv6->sin6_port);
    return true;
  }
#endif
  return false;
#endif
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

void WakeSocket::Open() {
  for (const char *host : {"127.0.0.1", "::1"}) {
    const Addresses addresses(host, 0, SOCK_DGRAM, true);
    for (const addrinfo *address = addresses.First(); address != nullptr; address = address->ai_next) {
      const OsSocket socket = ::socket(address->ai_family, address->ai_socktype, address->ai_protocol);
      if (socket == kNoOsSocket) {
        continue;
      }
      sockaddr_storage own{};
      OsSockLen size = sizeof(own);
      // NOLINTBEGIN(cppcoreguidelines-pro-type-reinterpret-cast): the sockets API works this way
      if (::bind(socket, address->ai_addr, static_cast<OsSockLen>(address->ai_addrlen)) == 0 &&
          ::getsockname(socket, reinterpret_cast<sockaddr *>(&own), &size) == 0 &&
          ::connect(socket, reinterpret_cast<const sockaddr *>(&own), size) == 0) {
        // NOLINTEND(cppcoreguidelines-pro-type-reinterpret-cast)
        PrepareSocket(socket, false);
        socket_.store(socket);
        closed_.store(false);
        return;
      }
      CloseOsSocket(socket);
    }
  }
}

void WakeSocket::Close() {
  closed_.store(true);
  while (wakers_.load() != 0) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));  // for as long as one send() takes
  }
  const OsSocket socket = socket_.exchange(kNoOsSocket);
  if (socket != kNoOsSocket) {
    CloseOsSocket(socket);
  }
  pending_.store(false);
}

bool WakeSocket::Wake() noexcept {
  // Nothing in here but what a signal handler may do. See Close() for the order of the first two steps.
  wakers_.fetch_add(1);
  bool woken = false;
  if (!closed_.load()) {
    const OsSocket socket = socket_.load();
    if (socket != kNoOsSocket) {
      if (pending_.exchange(true)) {
        woken = true;  // the server has not seen the last one yet
      } else {
        const char byte = 0;
        woken = ::send(socket, &byte, 1, kSendFlags) == 1;
        if (!woken) {
          pending_.store(false);  // nothing is on its way: the next call has to try again
        }
      }
    }
  }
  wakers_.fetch_sub(1);
  return woken;
}

void WakeSocket::Drain() noexcept {
  // The datagram first, then the flag. The other way round, a Wake() in between would set the flag and send a
  // datagram that is taken here: the flag would stay set with nothing on the way, and no later Wake() would send
  // anything. This way a Wake() in between sends nothing and its flag is cleared, which loses nothing: the server's
  // wait has ended, and that is all a Wake() asks for.
  const OsSocket socket = socket_.load(std::memory_order_relaxed);
  char woken[8];
  while (::recv(socket, woken, sizeof(woken), 0) > 0) {
  }
  pending_.store(false);
}

}  // namespace detail
}  // namespace supermb
