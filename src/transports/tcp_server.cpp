#include "super_modbus/transports/tcp_server.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <climits>
#include <thread>
#include <utility>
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
  total.deferred += part.deferred;
  total.bad_frames += part.bad_frames;
}

int64_t MillisecondsSince(Clock::time_point since, Clock::time_point now) {
  return std::chrono::duration_cast<std::chrono::milliseconds>(now - since).count();
}

struct Connection {
  Connection(OsSocket os_socket, core::UnitMap &units, ByteOrder order, Clock::time_point now, uint32_t id,
             std::string address_text, uint16_t port)
      : socket(os_socket),
        session(units, order),
        address(std::move(address_text)),
        client{id, address.c_str(), port},
        last_request(now),
        stalled_since(now) {}
  ~Connection() { detail::CloseOsSocket(socket); }
  Connection(const Connection &) = delete;
  Connection &operator=(const Connection &) = delete;

  [[nodiscard]] bool HasUnsent() const noexcept { return sent < unsent.size(); }

  OsSocket socket;
  core::ServerSession<core::MbapFraming> session;
  std::string address;  // what `client.address` points to: the connection is never moved
  TcpClient client;
  std::vector<uint8_t> unsent;  // replies the client has not taken yet, from `sent` on
  size_t sent{0};
  Clock::time_point last_request;             // when bytes last arrived
  Clock::time_point stalled_since;            // when the client first did not take a reply
  bool done{false};                           // to be closed once nothing of the server is at work on it
  bool told{false};                           // the disconnect function has heard of it
  TcpDisconnect why{TcpDisconnect::kClosed};  // if `done`
};

/** @brief Counts the calls of the server that are at work, so that connections are removed by the outermost only. */
class Busy {
 public:
  explicit Busy(int &depth) noexcept
      : depth_(depth) {
    ++depth_;
  }
  ~Busy() { --depth_; }
  Busy(const Busy &) = delete;
  Busy &operator=(const Busy &) = delete;

 private:
  int &depth_;
};

/**
 * @brief A socket that Wake() writes to and Poll() watches along with the clients: a UDP socket on the loopback
 *        address, connected to itself. Every system the transports run on has that, unlike pipes or event objects
 *        that could be waited for together with sockets, and nobody else can write to it.
 */
OsSocket OpenWakeSocket() {
  for (const char *host : {"127.0.0.1", "::1"}) {
    const detail::Addresses addresses(host, 0, SOCK_DGRAM, true);
    for (const addrinfo *address = addresses.First(); address != nullptr; address = address->ai_next) {
      const OsSocket socket = ::socket(address->ai_family, address->ai_socktype, address->ai_protocol);
      if (socket == detail::kNoOsSocket) {
        continue;
      }
      sockaddr_storage own{};
      detail::OsSockLen size = sizeof(own);
      // NOLINTBEGIN(cppcoreguidelines-pro-type-reinterpret-cast): the sockets API works this way
      if (::bind(socket, address->ai_addr, static_cast<detail::OsSockLen>(address->ai_addrlen)) == 0 &&
          ::getsockname(socket, reinterpret_cast<sockaddr *>(&own), &size) == 0 &&
          ::connect(socket, reinterpret_cast<const sockaddr *>(&own), size) == 0) {
        // NOLINTEND(cppcoreguidelines-pro-type-reinterpret-cast)
        detail::PrepareSocket(socket, false);
        return socket;
      }
      detail::CloseOsSocket(socket);
    }
  }
  return detail::kNoOsSocket;
}

}  // namespace

struct TcpServer::Impl final : core::UnitMap {
  explicit Impl(ByteOrder byte_order)
      : order(byte_order) {}
  ~Impl() { CloseWake(); }
  Impl(const Impl &) = delete;
  Impl &operator=(const Impl &) = delete;

  // The units, as the sessions of all connections look them up
  core::Unit *Find(uint8_t unit_id) override { return by_id[unit_id]; }
  core::Unit *At(size_t index) override { return index < units.size() ? units[index].unit.get() : nullptr; }
  bool AddUnit(uint8_t unit_id, core::DataModel &model, ByteOrder unit_order);

  int PollOnce(uint32_t timeout_ms);
  void Accept(Clock::time_point now);
  /** @brief Read what a client has sent and answer it. @return the number of requests served or put off */
  int Receive(Connection &connection, Clock::time_point now);
  /** @brief Show a frame to the send and trace functions, and send what they leave of it. */
  void Deliver(Connection &connection, core::ByteSpan frame, size_t size, Clock::time_point now);
  void Send(Connection &connection, core::ByteView reply, Clock::time_point now);
  void Flush(Connection &connection, Clock::time_point now);
  void Drop(Connection &connection, TcpDisconnect why);
  /** @brief Close and forget the connections that are done, unless a call further out is at work on them. */
  void RemoveDone();
  void CloseWake();
  [[nodiscard]] Connection *FindClient(uint32_t client_id) const;
  /** @brief How long Poll() may wait at most before a client has to be disconnected for being idle or stalled. */
  [[nodiscard]] int WaitFor(uint32_t timeout_ms, Clock::time_point now) const;
  void ConfigureSession(Connection &connection);

  static void OnTrace(void *impl, const core::TraceEvent &event);
  static core::RequestDecision OnRequest(void *impl, const core::RequestInfo &request);

  struct UnitEntry {
    uint8_t id;
    std::unique_ptr<core::Unit> unit;
  };
  std::vector<UnitEntry> units;           // in the order they were added
  std::array<core::Unit *, 256> by_id{};  // the same, for a request to find its unit in one step
  ByteOrder order;
  bool accept_any_unit{false};

  TcpListener listener;
  std::vector<std::unique_ptr<Connection>> connections;
  std::vector<OsPollFd> watched;  // kept between calls, so that Poll() does not allocate
  Connection *current{nullptr};   // whose bytes are being dealt with
  int busy{0};                    // calls of the server that are at work, see Busy
  uint32_t last_client_id{0};

  // What Wake() works with, which other threads and signal handlers call: see OpenWakeSocket() and CloseWake()
  std::atomic<OsSocket> wake{detail::kNoOsSocket};  // open while the server listens
  std::atomic<bool> wake_pending{false};            // so that many calls of Wake() cost one datagram
  std::atomic<bool> wake_closed{true};              // from here on Wake() leaves the socket alone
  std::atomic<int> wakers{0};                       // calls of Wake() that may be using the socket right now

  size_t max_clients{32};
  uint32_t idle_timeout_ms{0};
  uint32_t write_timeout_ms{5000};
  uint32_t keepalive_idle_s{60};
  uint32_t keepalive_interval_s{10};
  uint32_t keepalive_probes{3};

  AcceptFunction accept{nullptr};
  void *accept_context{nullptr};
  DisconnectFunction on_disconnect{nullptr};
  void *on_disconnect_context{nullptr};
  RequestFunction on_request{nullptr};
  void *on_request_context{nullptr};
  SendFunction on_send{nullptr};
  void *on_send_context{nullptr};
  core::TraceFunction trace{nullptr};
  void *trace_context{nullptr};

  core::ServerCounters closed_counters{};  // of the connections that are gone
  TcpServerStats stats{};
};

bool TcpServer::Impl::AddUnit(uint8_t unit_id, core::DataModel &model, ByteOrder unit_order) {
  if (by_id[unit_id] != nullptr) {
    return false;
  }
  units.push_back(UnitEntry{unit_id, std::make_unique<core::Unit>(model, unit_order)});
  by_id[unit_id] = units.back().unit.get();
  return true;
}

// cppcheck-suppress constParameterCallback ; the signature is the core's
void TcpServer::Impl::OnTrace(void *impl, const core::TraceEvent &event) {
  // What a session sends is traced by Deliver(), after the send function has had its say
  const Impl &self = *static_cast<const Impl *>(impl);
  if (event.kind == core::TraceKind::kReceived && self.trace != nullptr) {
    self.trace(self.trace_context, event);
  }
}

// cppcheck-suppress constParameterCallback ; the signature is the core's
core::RequestDecision TcpServer::Impl::OnRequest(void *impl, const core::RequestInfo &request) {
  const Impl &self = *static_cast<const Impl *>(impl);
  if (self.on_request == nullptr || self.current == nullptr) {
    return core::RequestDecision::Execute();
  }
  if (self.current->done) {
    return core::RequestDecision::Ignore();  // disconnected while more of its requests were waiting to be looked at
  }
  const TcpRequest asked{self.current->client,  request.unit_id, request.transaction_id,
                         request.function_code, request.pdu,     request.known};
  return self.on_request(self.on_request_context, asked);
}

void TcpServer::Impl::ConfigureSession(Connection &connection) {
  connection.session.SetAcceptAnyUnitId(accept_any_unit);
  connection.session.SetTrace(trace != nullptr ? &Impl::OnTrace : nullptr, this);
  connection.session.SetOnRequest(on_request != nullptr ? &Impl::OnRequest : nullptr, this);
}

void TcpServer::Impl::Drop(Connection &connection, TcpDisconnect why) {
  if (connection.done) {
    return;
  }
  connection.done = true;
  connection.why = why;
  switch (why) {
    case TcpDisconnect::kClosed:
      ++stats.closed;
      break;
    case TcpDisconnect::kNotModbus:
      ++stats.not_modbus;
      break;
    case TcpDisconnect::kIdle:
      ++stats.idle;
      break;
    case TcpDisconnect::kDisplaced:
      ++stats.displaced;
      break;
    case TcpDisconnect::kStalled:
      ++stats.stalled;
      break;
    case TcpDisconnect::kByServer:
      ++stats.disconnected;
      break;
  }
}

void TcpServer::Impl::RemoveDone() {
  if (busy != 0) {
    return;  // the call that is at work removes them when it is through
  }
  {
    const Busy at_work(busy);
    // The disconnect function may disconnect others, which are then told of as well
    for (bool found = true; found;) {
      found = false;
      for (size_t i = 0; i < connections.size(); ++i) {
        Connection &connection = *connections[i];
        if (connection.done && !connection.told) {
          connection.told = true;
          found = true;
          Add(closed_counters, connection.session.Counters());
          if (on_disconnect != nullptr) {
            on_disconnect(on_disconnect_context, connection.client, connection.why);
          }
        }
      }
    }
  }
  connections.erase(std::remove_if(connections.begin(), connections.end(),
                                   [](const std::unique_ptr<Connection> &connection) { return connection->told; }),
                    connections.end());
}

/**
 * @brief Give the socket Wake() uses back to the system, without a Wake() in another thread ever using it afterwards.
 *
 * The number the system gave the socket goes to the next thing the program opens, and a Wake() that still held it
 * would write into that. So Wake() says that it is at work before it looks whether the socket is closed, and this
 * says that the socket is closed before it looks whether a Wake() is at work: whichever comes second sees the other.
 * No lock, because Wake() may be a signal handler that interrupted this very function.
 */
void TcpServer::Impl::CloseWake() {
  wake_closed.store(true);
  while (wakers.load() != 0) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));  // for as long as one send() takes
  }
  const OsSocket socket = wake.exchange(detail::kNoOsSocket);
  if (socket != detail::kNoOsSocket) {
    detail::CloseOsSocket(socket);
  }
  wake_pending.store(false);
}

Connection *TcpServer::Impl::FindClient(uint32_t client_id) const {
  const auto found =
      std::find_if(connections.begin(), connections.end(), [client_id](const std::unique_ptr<Connection> &connection) {
        return connection->client.id == client_id && !connection->done;
      });
  return found != connections.end() ? found->get() : nullptr;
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
    std::string host;
    uint16_t port = 0;
    const bool told = detail::NumericAddress(address, size, host, port);
    if (!told) {
      host.clear();
      port = 0;
    }
    if (++last_client_id == 0) {
      ++last_client_id;  // after four thousand million clients
    }
    const uint32_t id = last_client_id;
    if (accept != nullptr) {
      // A client whose address cannot be told is not let in by guesswork
      const TcpClient asking{id, host.c_str(), port};
      if (!told || !accept(accept_context, asking)) {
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
      Drop(*oldest, TcpDisconnect::kDisplaced);
    }

    connections.push_back(std::make_unique<Connection>(socket, *this, order, now, id, std::move(host), port));
    ConfigureSession(*connections.back());
    ++stats.accepted;
  }
}

int TcpServer::Impl::Receive(Connection &connection, Clock::time_point now) {
  uint8_t received[kReadSize];
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): recv() takes char * on Windows
  const detail::OsSize count = ::recv(connection.socket, reinterpret_cast<char *>(received), sizeof(received), 0);
  if (count == 0) {
    Drop(connection, TcpDisconnect::kClosed);
    return 0;
  }
  if (count < 0) {
    const int error = detail::LastSocketError();
    if (!detail::IsWouldBlock(error) && !detail::IsInterrupted(error)) {
      Drop(connection, TcpDisconnect::kClosed);
    }
    return 0;
  }
  connection.last_request = now;

  const core::ServerCounters before = connection.session.Counters();
  core::ByteView in(received, static_cast<size_t>(count));
  uint8_t reply[core::MbapFraming::kMaxAduSize];
  while (const size_t size = connection.session.Process(in, reply)) {
    Deliver(connection, reply, size, now);
    if (connection.done) {
      break;
    }
  }
  const core::ServerCounters after = connection.session.Counters();
  if (connection.session.Failed()) {
    // Not Modbus TCP: there is no way to find the next frame in it
    Drop(connection, TcpDisconnect::kNotModbus);
  }
  return static_cast<int>((after.requests - before.requests) + (after.deferred - before.deferred));
}

void TcpServer::Impl::Deliver(Connection &connection, core::ByteSpan frame, size_t size, Clock::time_point now) {
  if (on_send != nullptr) {
    on_send(on_send_context, connection.client, frame, size);
    size = std::min(size, frame.size());
    if (size == 0) {
      return;
    }
  }
  const core::ByteView bytes(frame.data(), size);
  if (trace != nullptr) {
    trace(trace_context, core::TraceEvent{core::TraceKind::kSent, bytes});
  }
  if (!connection.done) {
    Send(connection, bytes, now);
  }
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
        Drop(connection, TcpDisconnect::kClosed);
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
      Drop(connection, TcpDisconnect::kClosed);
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

int TcpServer::Impl::PollOnce(uint32_t timeout_ms) {
  // The listener first, then what Wake() writes to, then the clients in their order: a client is watched for room
  // to write while replies of its are waiting, and for requests otherwise, so that one that does not read is not
  // read from either
  watched.clear();
  OsPollFd entry{};
  entry.fd = Native(listener.Handle());
  entry.events = kPollRead;
  watched.push_back(entry);
  const OsSocket wake_socket = wake.load(std::memory_order_relaxed);
  if (wake_socket != detail::kNoOsSocket) {
    entry.fd = wake_socket;
    watched.push_back(entry);
  }
  const size_t first_client = watched.size();
  for (const auto &connection : connections) {
    entry.fd = connection->socket;
    entry.events = connection->HasUnsent() ? kPollWrite : kPollRead;
    watched.push_back(entry);
  }

  const int ready = PollSockets(watched.data(), watched.size(), WaitFor(timeout_ms, Clock::now()));
  const Clock::time_point now = Clock::now();
  int served = 0;
  if (ready > 0) {
    if (wake_socket != detail::kNoOsSocket && watched[1].revents != 0) {
      // The datagram first, then the flag. The other way round, a Wake() in between would set the flag and send a
      // datagram that is taken here: the flag would stay set with nothing on the way, and no later Wake() would
      // send anything. This way a Wake() in between sends nothing and its flag is cleared, which loses nothing:
      // this call returns after it, and that is all a Wake() asks for.
      char woken[8];
      while (::recv(wake_socket, woken, sizeof(woken), 0) > 0) {
      }
      wake_pending.store(false);
    }
    // Only the clients that were watched: Accept() adds to the list
    const size_t count = connections.size();
    for (size_t i = 0; i < count; ++i) {
      if (watched[i + first_client].revents == 0) {
        continue;
      }
      Connection &connection = *connections[i];
      if (connection.done) {
        continue;  // disconnected by one of the functions called for a client before it
      }
      current = &connection;
      if (connection.HasUnsent()) {
        Flush(connection, now);  // fails, and drops the client, if the connection is gone
      } else {
        served += Receive(connection, now);
      }
      current = nullptr;
    }
    if (watched[0].revents != 0) {
      Accept(now);
    }
  }

  for (const auto &connection : connections) {
    if (connection->HasUnsent()) {
      if (MillisecondsSince(connection->stalled_since, now) >= static_cast<int64_t>(write_timeout_ms)) {
        Drop(*connection, TcpDisconnect::kStalled);
      }
    } else if (idle_timeout_ms != 0 &&
               MillisecondsSince(connection->last_request, now) >= static_cast<int64_t>(idle_timeout_ms)) {
      Drop(*connection, TcpDisconnect::kIdle);
    }
  }
  return served;
}

TcpServer::TcpServer(ByteOrder order)
    : impl_(std::make_unique<Impl>(order)) {
}

TcpServer::TcpServer(core::DataModel &model, uint8_t unit_id, ByteOrder order)
    : impl_(std::make_unique<Impl>(order)) {
  (void)impl_->AddUnit(unit_id, model, order);
}

TcpServer::TcpServer(SlaveBase &slave)
    : impl_(std::make_unique<Impl>(slave.GetByteOrder())) {
  (void)impl_->AddUnit(slave.GetId(), slave.Model(), slave.GetByteOrder());
  impl_->accept_any_unit = slave.GetAcceptAnyUnitId();
}

TcpServer::~TcpServer() = default;

bool TcpServer::AddUnit(uint8_t unit_id, core::DataModel &model) {
  return impl_->AddUnit(unit_id, model, impl_->order);
}

bool TcpServer::AddUnit(SlaveBase &slave) {
  return impl_->AddUnit(slave.GetId(), slave.Model(), slave.GetByteOrder());
}

bool TcpServer::RemoveUnit(uint8_t unit_id) {
  Impl &impl = *impl_;
  if (impl.by_id[unit_id] == nullptr) {
    return false;
  }
  impl.by_id[unit_id] = nullptr;
  impl.units.erase(std::remove_if(impl.units.begin(), impl.units.end(),
                                  [unit_id](const Impl::UnitEntry &entry) { return entry.id == unit_id; }),
                   impl.units.end());
  return true;
}

size_t TcpServer::Units() const noexcept {
  return impl_->units.size();
}

bool TcpServer::Listen(const std::string &bind_address, uint16_t port) {
  Close();
  if (!detail::SocketsReady()) {
    return false;
  }
  impl_->listener = TcpListener(bind_address, port);
  if (!impl_->listener.IsOpen()) {
    return false;
  }
  impl_->wake.store(OpenWakeSocket());  // Close() left none
  impl_->wake_closed.store(false);
  return true;
}

bool TcpServer::IsOpen() const noexcept {
  return impl_->listener.IsOpen();
}

uint16_t TcpServer::Port() const noexcept {
  return impl_->listener.Port();
}

void TcpServer::Close() {
  Impl &impl = *impl_;
  for (const auto &connection : impl.connections) {
    if (!connection->done) {
      connection->done = true;
      connection->why = TcpDisconnect::kByServer;
    }
  }
  impl.RemoveDone();
  impl.listener.Close();
  impl.CloseWake();
}

int TcpServer::Poll(uint32_t timeout_ms) {
  Impl &impl = *impl_;
  if (!impl.listener.IsOpen()) {
    return -1;
  }
  int served = 0;
  {
    const Busy at_work(impl.busy);
    served = impl.PollOnce(timeout_ms);
  }
  impl.RemoveDone();
  return served;
}

bool TcpServer::Wake() noexcept {
  // Nothing in here but what a signal handler may do. See CloseWake() for the order of the first two steps.
  Impl &impl = *impl_;
  impl.wakers.fetch_add(1);
  bool woken = false;
  if (!impl.wake_closed.load()) {
    const OsSocket socket = impl.wake.load();
    if (socket != detail::kNoOsSocket) {
      if (impl.wake_pending.exchange(true)) {
        woken = true;  // Poll() has not seen the last one yet
      } else {
        const char byte = 0;
        woken = ::send(socket, &byte, 1, detail::kSendFlags) == 1;
        if (!woken) {
          impl.wake_pending.store(false);  // nothing is on its way: the next call has to try again
        }
      }
    }
  }
  impl.wakers.fetch_sub(1);
  return woken;
}

bool TcpServer::CanWake() const noexcept {
  return impl_->wake.load() != detail::kNoOsSocket;
}

size_t TcpServer::Clients() const noexcept {
  const auto &connections = impl_->connections;
  return static_cast<size_t>(
      std::count_if(connections.begin(), connections.end(),
                    [](const std::unique_ptr<Connection> &connection) { return !connection->done; }));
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
    impl_->ConfigureSession(*connection);
  }
}

void TcpServer::SetAccept(AcceptFunction function, void *context) noexcept {
  impl_->accept = function;
  impl_->accept_context = context;
}

void TcpServer::SetOnDisconnect(DisconnectFunction function, void *context) noexcept {
  impl_->on_disconnect = function;
  impl_->on_disconnect_context = context;
}

const TcpClient *TcpServer::CurrentClient() const noexcept {
  return impl_->current != nullptr ? &impl_->current->client : nullptr;
}

bool TcpServer::Disconnect(uint32_t client_id) {
  Impl &impl = *impl_;
  Connection *connection = impl.FindClient(client_id);
  if (connection == nullptr) {
    return false;
  }
  impl.Drop(*connection, TcpDisconnect::kByServer);
  impl.RemoveDone();
  return true;
}

void TcpServer::SetOnRequest(RequestFunction function, void *context) noexcept {
  impl_->on_request = function;
  impl_->on_request_context = context;
  for (const auto &connection : impl_->connections) {
    impl_->ConfigureSession(*connection);
  }
}

bool TcpServer::Reply(const TcpRequestId &to, core::ByteView pdu) {
  Impl &impl = *impl_;
  Connection *connection = impl.FindClient(to.client);
  if (connection == nullptr) {
    return false;
  }
  std::array<uint8_t, core::MbapFraming::kMaxAduSize> frame{};
  const size_t size = connection->session.EncodeReply(to.request, pdu, frame);
  if (size == 0) {
    return false;
  }
  bool sent = false;
  {
    const Busy at_work(impl.busy);
    Connection *const before = impl.current;  // the request function may answer the request it is asked about
    impl.current = connection;
    impl.Deliver(*connection, frame, size, Clock::now());
    impl.current = before;
    sent = !connection->done;
  }
  impl.RemoveDone();
  return sent;
}

bool TcpServer::ReplyException(const TcpRequestId &to, ExceptionCode code) {
  std::array<uint8_t, 2> pdu{};
  return Reply(to, core::ByteView(pdu.data(), core::BuildException(to.request.function_code, code, pdu)));
}

void TcpServer::SetOnSend(SendFunction function, void *context) noexcept {
  impl_->on_send = function;
  impl_->on_send_context = context;
}

void TcpServer::SetTrace(core::TraceFunction function, void *context) noexcept {
  impl_->trace = function;
  impl_->trace_context = context;
  for (const auto &connection : impl_->connections) {
    impl_->ConfigureSession(*connection);
  }
}

core::ServerCounters TcpServer::Counters() const noexcept {
  core::ServerCounters total = impl_->closed_counters;
  for (const auto &connection : impl_->connections) {
    if (!connection->told) {
      Add(total, connection->session.Counters());
    }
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
