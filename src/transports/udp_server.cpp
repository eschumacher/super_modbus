#include "super_modbus/transports/udp_server.hpp"

#include <array>
#include <string>
#include "os_socket.hpp"
#include "super_modbus/blocking/slave.hpp"
#include "super_modbus/core/core.hpp"
#include "unit_list.hpp"

namespace supermb {

namespace {

using detail::kNoOsSocket;
using detail::OsSocket;

constexpr size_t kDatagramSize = 512;  // more than the largest Modbus frame
constexpr int kDatagramsPerPoll = 64;  // so that a flood of datagrams does not keep Poll() from returning

}  // namespace

struct UdpServer::Impl {
  explicit Impl(ByteOrder byte_order)
      : order(byte_order),
        session(units, byte_order) {}
  ~Impl() { CloseSocket(); }
  Impl(const Impl &) = delete;
  Impl &operator=(const Impl &) = delete;

  void CloseSocket() {
    if (socket != kNoOsSocket) {
      detail::CloseOsSocket(socket);
      socket = kNoOsSocket;
      port = 0;
    }
    wake.Close();
  }

  /** @brief Take one datagram and answer it. @return false if none was waiting */
  bool Receive(int &served);
  void Send(core::ByteView reply, const sockaddr_storage &to, detail::OsSockLen to_size);

  detail::UnitList units;
  ByteOrder order;
  core::ServerSession<core::MbapFraming> session;

  OsSocket socket{kNoOsSocket};
  uint16_t port{0};
  detail::WakeSocket wake;

  std::string address;  // of the sender of the datagram being answered: what `client.address` points to
  UdpClient client{"", 0};
  bool serving{false};

  UdpServerStats stats{};
};

bool UdpServer::Impl::Receive(int &served) {
  std::array<uint8_t, kDatagramSize> datagram{};
  sockaddr_storage sender{};
  detail::OsSockLen sender_size = sizeof(sender);
  // NOLINTBEGIN(cppcoreguidelines-pro-type-reinterpret-cast): the sockets API works this way
  auto count =
      ::recvfrom(socket, reinterpret_cast<char *>(datagram.data()), static_cast<detail::OsSize>(datagram.size()), 0,
                 reinterpret_cast<sockaddr *>(&sender), &sender_size);
  // NOLINTEND(cppcoreguidelines-pro-type-reinterpret-cast)
  if (count < 0) {
    const int error = detail::LastSocketError();
    if (detail::IsTruncated(error)) {
      count = static_cast<decltype(count)>(datagram.size());  // too long to be Modbus; what fits says so
    } else {
      // Nothing has arrived, or news of a reply that nobody received, which is no reason to stop: the next call
      // of Poll() waits again
      return detail::IsRefused(error) || detail::IsInterrupted(error);
    }
  }
  ++stats.datagrams;

  uint16_t sender_port = 0;
  if (!detail::NumericAddress(sender, sender_size, address, sender_port)) {
    address.clear();
    sender_port = 0;
  }
  client = UdpClient{address.c_str(), sender_port};
  serving = true;

  const core::ServerCounters before = session.Counters();
  core::ByteView in(datagram.data(), static_cast<size_t>(count));
  std::array<uint8_t, core::MbapFraming::kMaxAduSize> reply{};
  // One frame per datagram: what follows a first frame is not looked at, and a frame that is cut short is
  // forgotten with the datagram it came in
  const size_t size = session.Process(in, reply);
  session.Reset();
  if (size != 0) {
    Send(core::ByteView(reply.data(), size), sender, sender_size);
  }
  const core::ServerCounters after = session.Counters();
  served += static_cast<int>(after.requests - before.requests);
  serving = false;
  return true;
}

void UdpServer::Impl::Send(core::ByteView reply, const sockaddr_storage &to, detail::OsSockLen to_size) {
  for (int attempt = 0; attempt < 2; ++attempt) {
    // NOLINTBEGIN(cppcoreguidelines-pro-type-reinterpret-cast): the sockets API works this way
    const auto count =
        ::sendto(socket, reinterpret_cast<const char *>(reply.data()), static_cast<detail::OsSize>(reply.size()),
                 detail::kSendFlags, reinterpret_cast<const sockaddr *>(&to), to_size);
    // NOLINTEND(cppcoreguidelines-pro-type-reinterpret-cast)
    if (count >= 0) {
      return;
    }
    const int error = detail::LastSocketError();
    if (!detail::IsRefused(error) && !detail::IsInterrupted(error)) {
      break;  // no room to send it, or no way there: the client asks again, as it does when a datagram is lost
    }
    // News of an earlier datagram, or a signal: this one has not been sent yet
  }
  ++stats.unsent;
}

UdpServer::UdpServer(ByteOrder order)
    : impl_(std::make_unique<Impl>(order)) {
}

UdpServer::UdpServer(core::DataModel &model, uint8_t unit_id, ByteOrder order)
    : impl_(std::make_unique<Impl>(order)) {
  (void)impl_->units.Add(unit_id, model, order);
}

UdpServer::UdpServer(SlaveBase &slave)
    : impl_(std::make_unique<Impl>(slave.GetByteOrder())) {
  (void)impl_->units.Add(slave.GetId(), slave.Model(), slave.GetByteOrder());
  impl_->session.SetAcceptAnyUnitId(slave.GetAcceptAnyUnitId());
}

UdpServer::~UdpServer() = default;

bool UdpServer::Bind(const std::string &bind_address, uint16_t port) {
  Close();
  if (!detail::SocketsReady()) {
    return false;
  }
  Impl &impl = *impl_;
  const detail::Addresses addresses(bind_address, port, SOCK_DGRAM, true);
  for (const addrinfo *address = addresses.First(); address != nullptr; address = address->ai_next) {
    const OsSocket socket = ::socket(address->ai_family, address->ai_socktype, address->ai_protocol);
    if (socket == kNoOsSocket) {
      continue;
    }
    if (::bind(socket, address->ai_addr, static_cast<detail::OsSockLen>(address->ai_addrlen)) == 0) {
      detail::PrepareSocket(socket, false);
      impl.socket = socket;
      impl.port = detail::LocalPort(socket);
      impl.wake.Open();
      return true;
    }
    detail::CloseOsSocket(socket);
  }
  return false;
}

bool UdpServer::IsOpen() const noexcept {
  return impl_->socket != kNoOsSocket;
}

uint16_t UdpServer::Port() const noexcept {
  return impl_->port;
}

void UdpServer::Close() {
  impl_->CloseSocket();
}

bool UdpServer::AddUnit(uint8_t unit_id, core::DataModel &model) {
  return impl_->units.Add(unit_id, model, impl_->order);
}

bool UdpServer::AddUnit(SlaveBase &slave) {
  return impl_->units.Add(slave.GetId(), slave.Model(), slave.GetByteOrder());
}

bool UdpServer::RemoveUnit(uint8_t unit_id) {
  return impl_->units.Remove(unit_id);
}

size_t UdpServer::Units() const noexcept {
  return impl_->units.Size();
}

int UdpServer::Poll(uint32_t timeout_ms) {
  Impl &impl = *impl_;
  if (impl.socket == kNoOsSocket) {
    return -1;
  }
  std::array<detail::OsPollFd, 2> watched{};
  watched[0].fd = impl.socket;
  watched[0].events = detail::kPollRead;
  size_t count = 1;
  const OsSocket wake_socket = impl.wake.Handle();
  if (wake_socket != kNoOsSocket) {
    watched[1].fd = wake_socket;
    watched[1].events = detail::kPollRead;
    count = 2;
  }
  int wait = -1;  // without a time limit
  if (timeout_ms != kWaitForever) {
    wait = static_cast<int>(timeout_ms > 0x7FFFFFFFU ? 0x7FFFFFFFU : timeout_ms);
  }
  int served = 0;
  if (detail::PollSockets(watched.data(), count, wait) > 0) {
    if (count == 2 && watched[1].revents != 0) {
      impl.wake.Drain();
    }
    if (watched[0].revents != 0) {
      for (int i = 0; i < kDatagramsPerPoll && impl.Receive(served); ++i) {
      }
    }
  }
  return served;
}

bool UdpServer::Wake() noexcept {
  return impl_->wake.Wake();
}

bool UdpServer::CanWake() const noexcept {
  return impl_->wake.IsOpen();
}

void UdpServer::SetAcceptAnyUnitId(bool accept) noexcept {
  impl_->session.SetAcceptAnyUnitId(accept);
}

const UdpClient *UdpServer::CurrentClient() const noexcept {
  return impl_->serving ? &impl_->client : nullptr;
}

void UdpServer::SetTrace(core::TraceFunction function, void *context) noexcept {
  impl_->session.SetTrace(function, context);
}

core::ServerCounters UdpServer::Counters() const noexcept {
  return impl_->session.Counters();
}

const UdpServerStats &UdpServer::Stats() const noexcept {
  return impl_->stats;
}

void UdpServer::ResetCounters() noexcept {
  impl_->session.ResetCounters();
  impl_->stats = UdpServerStats();
}

}  // namespace supermb
