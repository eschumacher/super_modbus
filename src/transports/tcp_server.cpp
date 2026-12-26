#include "super_modbus/transports/tcp_server.hpp"

#include <algorithm>
#include <chrono>
#include <climits>
#include <cstdlib>
#include <vector>
#include "os_socket.hpp"
#include "super_modbus/blocking/slave.hpp"
#include "super_modbus/core/core.hpp"

namespace supermb {

namespace {

using detail::Native;
using detail::OsSocket;
using Clock = std::chrono::steady_clock;

#ifdef _WIN32
using OsPollFd = WSAPOLLFD;
constexpr short kPollRead = POLLRDNORM;
constexpr short kPollWrite = POLLWRNORM;
int PollSockets(OsPollFd *watched, size_t count, int timeout_ms) {
  return ::WSAPoll(watched, static_cast<ULONG>(count), timeout_ms);
}
#else
using OsPollFd = pollfd;
constexpr short kPollRead = POLLIN;
constexpr short kPollWrite = POLLOUT;
int PollSockets(OsPollFd *watched, size_t count, int timeout_ms) {
  return ::poll(watched, static_cast<nfds_t>(count), timeout_ms);
}
#endif

constexpr size_t kReadSize = 512;
constexpr int kAcceptsPerPoll = 16;  // so that a flood of connections does not keep the clients waiting

void Add(core::ServerCounters &total, const core::ServerCounters &part) {
  total.requests += part.requests;
  total.replies += part.replies;
  total.exceptions += part.exceptions;
  total.broadcasts += part.broadcasts;
  total.ignored += part.ignored;
  total.bad_frames += part.bad_frames;
}

int64_t MillisecondsSince(Clock::time_point since, Clock::time_point now) {
  return std::chrono::duration_cast<std::chrono::milliseconds>(now - since).count();
}

struct Connection {
  Connection(OsSocket os_socket, core::DataModel &model, uint8_t unit_id, ByteOrder order, Clock::time_point now)
      : socket(os_socket),
        session(model, unit_id, order),
        last_request(now),
        stalled_since(now) {}
  ~Connection() { detail::CloseOsSocket(socket); }
  Connection(const Connection &) = delete;
  Connection &operator=(const Connection &) = delete;

  [[nodiscard]] bool HasUnsent() const noexcept { return sent < unsent.size(); }

  OsSocket socket;
  core::ServerSession<core::MbapFraming> session;
  std::vector<uint8_t> unsent;  // replies the client has not taken yet, from `sent` on
  size_t sent{0};
  Clock::time_point last_request;   // when bytes last arrived
  Clock::time_point stalled_since;  // when the client first did not take a reply
  bool done{false};                 // to be closed at the end of this Poll()
};

}  // namespace

struct TcpServer::Impl {
  Impl(core::DataModel &data_model, uint8_t unit, ByteOrder byte_order)
      : model(data_model),
        unit_id(unit),
        order(byte_order) {}

  void Accept(Clock::time_point now);
  /** @brief Read what a client has sent and answer it. @return the number of requests served */
  int Receive(Connection &connection, Clock::time_point now);
  void Send(Connection &connection, core::ByteView reply, Clock::time_point now);
  void Flush(Connection &connection, Clock::time_point now);
  void Drop(Connection &connection, uint32_t TcpServerStats::*reason);
  void RemoveDone();
  /** @brief How long Poll() may wait at most before a client has to be disconnected for being idle or stalled. */
  [[nodiscard]] int WaitFor(uint32_t timeout_ms, Clock::time_point now) const;

  core::DataModel &model;
  uint8_t unit_id;
  ByteOrder order;
  bool accept_any_unit{false};

  TcpListener listener;
  std::vector<std::unique_ptr<Connection>> connections;
  std::vector<OsPollFd> watched;  // kept between calls, so that Poll() does not allocate

  size_t max_clients{32};
  uint32_t idle_timeout_ms{0};
  uint32_t write_timeout_ms{5000};
  uint32_t keepalive_idle_s{60};
  uint32_t keepalive_interval_s{10};
  uint32_t keepalive_probes{3};

  AcceptFunction accept{nullptr};
  void *accept_context{nullptr};
  core::TraceFunction trace{nullptr};
  void *trace_context{nullptr};

  core::ServerCounters closed_counters{};  // of the connections that are gone
  TcpServerStats stats{};
};

void TcpServer::Impl::Drop(Connection &connection, uint32_t TcpServerStats::*reason) {
  if (!connection.done) {
    connection.done = true;
    ++(stats.*reason);
  }
}

void TcpServer::Impl::RemoveDone() {
  for (const auto &connection : connections) {
    if (connection->done) {
      Add(closed_counters, connection->session.Counters());
    }
  }
  connections.erase(std::remove_if(connections.begin(), connections.end(),
                                   [](const std::unique_ptr<Connection> &connection) { return connection->done; }),
                    connections.end());
}

void TcpServer::Impl::Accept(Clock::time_point now) {
  for (int i = 0; i < kAcceptsPerPoll; ++i) {
    sockaddr_storage address{};
    detail::OsSockLen size = sizeof(address);
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): the sockets API works this way
    const OsSocket socket = ::accept(Native(listener.Handle()), reinterpret_cast<sockaddr *>(&address), &size);
    if (socket == detail::kNoOsSocket) {
      return;  // nobody else is waiting
    }
    if (accept != nullptr) {
      char host[NI_MAXHOST] = "";
      char service[NI_MAXSERV] = "";
      // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
      const int failed = ::getnameinfo(reinterpret_cast<const sockaddr *>(&address), size, host, sizeof(host), service,
                                       sizeof(service), NI_NUMERICHOST | NI_NUMERICSERV);
      // A client whose address cannot be told is not let in by guesswork
      if (failed != 0 || !accept(accept_context, host, static_cast<uint16_t>(std::strtoul(service, nullptr, 10)))) {
        detail::CloseOsSocket(socket);
        ++stats.refused;
        continue;
      }
    }
    detail::PrepareSocket(socket, true);
    if (keepalive_idle_s != 0) {
      (void)detail::SetKeepAlive(socket, keepalive_idle_s, keepalive_interval_s, keepalive_probes);
    }

    // Room for it: the client that has been silent the longest goes
    size_t open = 0;
    Connection *oldest = nullptr;
    for (const auto &connection : connections) {
      if (!connection->done) {
        ++open;
        if (oldest == nullptr || connection->last_request < oldest->last_request) {
          oldest = connection.get();
        }
      }
    }
    if (open >= max_clients && oldest != nullptr) {
      Drop(*oldest, &TcpServerStats::displaced);
    }

    connections.emplace_back(new Connection(socket, model, unit_id, order, now));
    Connection &connection = *connections.back();
    connection.session.SetAcceptAnyUnitId(accept_any_unit);
    connection.session.SetTrace(trace, trace_context);
    ++stats.accepted;
  }
}

int TcpServer::Impl::Receive(Connection &connection, Clock::time_point now) {
  uint8_t received[kReadSize];
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): recv() takes char * on Windows
  const detail::OsSize count = ::recv(connection.socket, reinterpret_cast<char *>(received), sizeof(received), 0);
  if (count == 0) {
    Drop(connection, &TcpServerStats::closed);
    return 0;
  }
  if (count < 0) {
    const int error = detail::LastSocketError();
    if (!detail::IsWouldBlock(error) && !detail::IsInterrupted(error)) {
      Drop(connection, &TcpServerStats::closed);
    }
    return 0;
  }
  connection.last_request = now;

  int served = 0;
  const uint32_t before = connection.session.Counters().requests;
  core::ByteView in(received, static_cast<size_t>(count));
  uint8_t reply[core::MbapFraming::kMaxAduSize];
  while (const size_t size = connection.session.Process(in, reply)) {
    Send(connection, core::ByteView(reply, size), now);
    if (connection.done) {
      break;
    }
  }
  served = static_cast<int>(connection.session.Counters().requests - before);
  if (connection.session.Failed()) {
    // Not Modbus TCP: there is no way to find the next frame in it
    Drop(connection, &TcpServerStats::not_modbus);
  }
  return served;
}

void TcpServer::Impl::Send(Connection &connection, core::ByteView reply, Clock::time_point now) {
  if (!connection.HasUnsent()) {
    // The usual case: the reply goes out at once and is never copied
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): send() takes char * on Windows
    const detail::OsSize count = ::send(connection.socket, reinterpret_cast<const char *>(reply.data()),
                                        static_cast<detail::OsSize>(reply.size()), detail::kSendFlags);
    if (count == static_cast<detail::OsSize>(reply.size())) {
      return;
    }
    if (count < 0) {
      const int error = detail::LastSocketError();
      if (!detail::IsWouldBlock(error) && !detail::IsInterrupted(error)) {
        Drop(connection, &TcpServerStats::closed);
        return;
      }
    }
    connection.unsent.clear();
    connection.sent = 0;
    connection.stalled_since = now;
    reply = reply.Skip(count > 0 ? static_cast<size_t>(count) : 0);
  }
  connection.unsent.insert(connection.unsent.end(), reply.begin(), reply.end());
}

void TcpServer::Impl::Flush(Connection &connection, Clock::time_point now) {
  while (connection.HasUnsent()) {
    const detail::OsSize count =
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): send() takes char * on Windows
        ::send(connection.socket, reinterpret_cast<const char *>(connection.unsent.data() + connection.sent),
               static_cast<detail::OsSize>(connection.unsent.size() - connection.sent), detail::kSendFlags);
    if (count > 0) {
      connection.sent += static_cast<size_t>(count);
      connection.stalled_since = now;  // it is taking them again
      continue;
    }
    const int error = detail::LastSocketError();
    if (detail::IsInterrupted(error)) {
      continue;
    }
    if (!detail::IsWouldBlock(error)) {
      Drop(connection, &TcpServerStats::closed);
    }
    return;
  }
  connection.unsent.clear();
  connection.sent = 0;
}

int TcpServer::Impl::WaitFor(uint32_t timeout_ms, Clock::time_point now) const {
  int64_t wait = timeout_ms == kWaitForever ? -1 : static_cast<int64_t>(timeout_ms);
  const auto limit = [&wait](int64_t left) {
    left = std::max<int64_t>(left, 0);
    if (wait < 0 || left < wait) {
      wait = left;
    }
  };
  for (const auto &connection : connections) {
    if (connection->HasUnsent()) {
      limit(static_cast<int64_t>(write_timeout_ms) - MillisecondsSince(connection->stalled_since, now));
    } else if (idle_timeout_ms != 0) {
      limit(static_cast<int64_t>(idle_timeout_ms) - MillisecondsSince(connection->last_request, now));
    }
  }
  return wait > INT_MAX ? INT_MAX : static_cast<int>(wait);
}

TcpServer::TcpServer(core::DataModel &model, uint8_t unit_id, ByteOrder order)
    : impl_(new Impl(model, unit_id, order)) {
}

TcpServer::TcpServer(SlaveBase &slave)
    : impl_(new Impl(slave.Model(), slave.GetId(), slave.GetByteOrder())) {
  impl_->accept_any_unit = slave.GetAcceptAnyUnitId();
}

TcpServer::~TcpServer() = default;

bool TcpServer::Listen(const std::string &bind_address, uint16_t port) {
  Close();
  if (!detail::SocketsReady()) {
    return false;
  }
  impl_->listener = TcpListener(bind_address, port);
  return impl_->listener.IsOpen();
}

bool TcpServer::IsOpen() const noexcept {
  return impl_->listener.IsOpen();
}

uint16_t TcpServer::Port() const noexcept {
  return impl_->listener.Port();
}

void TcpServer::Close() noexcept {
  for (const auto &connection : impl_->connections) {
    Add(impl_->closed_counters, connection->session.Counters());
  }
  impl_->connections.clear();
  impl_->listener.Close();
}

int TcpServer::Poll(uint32_t timeout_ms) {
  Impl &impl = *impl_;
  if (!impl.listener.IsOpen()) {
    return -1;
  }

  // The listener first, then the clients in their order: a client is watched for room to write while replies of
  // its are waiting, and for requests otherwise, so that one that does not read is not read from either
  std::vector<OsPollFd> &watched = impl.watched;
  watched.clear();
  OsPollFd entry{};
  entry.fd = Native(impl.listener.Handle());
  entry.events = kPollRead;
  watched.push_back(entry);
  for (const auto &connection : impl.connections) {
    entry.fd = connection->socket;
    entry.events = connection->HasUnsent() ? kPollWrite : kPollRead;
    watched.push_back(entry);
  }

  const int ready = PollSockets(watched.data(), watched.size(), impl.WaitFor(timeout_ms, Clock::now()));
  const Clock::time_point now = Clock::now();
  int served = 0;
  if (ready > 0) {
    // Only the clients that were watched: Accept() adds to the list
    const size_t count = impl.connections.size();
    for (size_t i = 0; i < count; ++i) {
      if (watched[i + 1].revents == 0) {
        continue;
      }
      Connection &connection = *impl.connections[i];
      if (connection.HasUnsent()) {
        impl.Flush(connection, now);  // fails, and drops the client, if the connection is gone
      } else {
        served += impl.Receive(connection, now);
      }
    }
    if (watched[0].revents != 0) {
      impl.Accept(now);
    }
  }

  for (const auto &connection : impl.connections) {
    if (connection->HasUnsent()) {
      if (MillisecondsSince(connection->stalled_since, now) >= static_cast<int64_t>(impl.write_timeout_ms)) {
        impl.Drop(*connection, &TcpServerStats::stalled);
      }
    } else if (impl.idle_timeout_ms != 0 &&
               MillisecondsSince(connection->last_request, now) >= static_cast<int64_t>(impl.idle_timeout_ms)) {
      impl.Drop(*connection, &TcpServerStats::idle);
    }
  }
  impl.RemoveDone();
  return served;
}

size_t TcpServer::Clients() const noexcept {
  return impl_->connections.size();
}

void TcpServer::SetMaxClients(size_t max_clients) {
  impl_->max_clients = std::max<size_t>(max_clients, 1);
}

void TcpServer::SetIdleTimeout(uint32_t timeout_ms) noexcept {
  impl_->idle_timeout_ms = timeout_ms;
}

void TcpServer::SetKeepAlive(uint32_t idle_s, uint32_t interval_s, uint32_t probes) noexcept {
  impl_->keepalive_idle_s = idle_s;
  impl_->keepalive_interval_s = interval_s;
  impl_->keepalive_probes = probes;
}

void TcpServer::SetWriteTimeout(uint32_t timeout_ms) noexcept {
  impl_->write_timeout_ms = timeout_ms;
}

void TcpServer::SetAcceptAnyUnitId(bool accept) noexcept {
  impl_->accept_any_unit = accept;
  for (const auto &connection : impl_->connections) {
    connection->session.SetAcceptAnyUnitId(accept);
  }
}

void TcpServer::SetAccept(AcceptFunction function, void *context) noexcept {
  impl_->accept = function;
  impl_->accept_context = context;
}

void TcpServer::SetTrace(core::TraceFunction function, void *context) noexcept {
  impl_->trace = function;
  impl_->trace_context = context;
  for (const auto &connection : impl_->connections) {
    connection->session.SetTrace(function, context);
  }
}

core::ServerCounters TcpServer::Counters() const noexcept {
  core::ServerCounters total = impl_->closed_counters;
  for (const auto &connection : impl_->connections) {
    Add(total, connection->session.Counters());
  }
  return total;
}

const TcpServerStats &TcpServer::Stats() const noexcept {
  return impl_->stats;
}

void TcpServer::ResetCounters() noexcept {
  impl_->closed_counters = core::ServerCounters();
  impl_->stats = TcpServerStats();
  for (const auto &connection : impl_->connections) {
    connection->session.ResetCounters();
  }
}

}  // namespace supermb
