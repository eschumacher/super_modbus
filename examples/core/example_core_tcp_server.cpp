/**
 * @file example_tcp_server.cpp
 * @brief A Modbus TCP server for many clients at once, on the portable core alone (C++11 and POSIX sockets)
 *
 *   ./example_tcp_server [port]       (default 5502)
 *
 * One thread, one poll() loop, no blocking calls. Each connection gets its own core::ServerSession, which turns
 * whatever bytes arrive (half a request, three requests at once) into replies; all sessions share one data model.
 * That model is the application's own class: here four plain arrays, in a real program whatever holds your data.
 */

#include <arpa/inet.h>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <vector>
#include "super_modbus/core/core.hpp"

namespace {

using supermb::ExceptionCode;
using namespace supermb::core;  // NOLINT(google-build-using-namespace)

/** @brief The data the server exposes. Override only what your device supports; the rest answers "illegal function". */
class Plant final : public DataModel {
 public:
  ExceptionCode ReadHoldingRegisters(uint16_t address, MutableRegisterView out) override {
    if (address + out.size() > kRegisters) {
      return ExceptionCode::kIllegalDataAddress;
    }
    for (size_t i = 0; i < out.size(); ++i) {
      out.Set(i, holding_[address + i]);
    }
    return ExceptionCode::kNone;
  }
  ExceptionCode WriteHoldingRegisters(uint16_t address, RegisterView values) override {
    if (address + values.size() > kRegisters) {
      return ExceptionCode::kIllegalDataAddress;  // nothing is written unless everything can be
    }
    for (size_t i = 0; i < values.size(); ++i) {
      holding_[address + i] = values[i];
    }
    return ExceptionCode::kNone;
  }
  ExceptionCode ReadInputRegisters(uint16_t address, MutableRegisterView out) override {
    if (address + out.size() > kRegisters) {
      return ExceptionCode::kIllegalDataAddress;
    }
    for (size_t i = 0; i < out.size(); ++i) {
      out.Set(i, static_cast<uint16_t>(requests_ + address + i));  // something that changes
    }
    return ExceptionCode::kNone;
  }
  ExceptionCode ReadCoils(uint16_t address, MutableBitView out) override {
    if (address + out.size() > kCoils) {
      return ExceptionCode::kIllegalDataAddress;
    }
    for (size_t i = 0; i < out.size(); ++i) {
      out.Set(i, coils_[address + i]);
    }
    return ExceptionCode::kNone;
  }
  ExceptionCode ReadDiscreteInputs(uint16_t address, MutableBitView out) override {
    return ReadCoils(address, out);  // this plant mirrors its coils
  }
  ExceptionCode WriteCoils(uint16_t address, BitView values) override {
    if (address + values.size() > kCoils) {
      return ExceptionCode::kIllegalDataAddress;
    }
    for (size_t i = 0; i < values.size(); ++i) {
      coils_[address + i] = values[i];
    }
    return ExceptionCode::kNone;
  }

  void CountRequest() { ++requests_; }

 private:
  static constexpr size_t kRegisters = 1000;
  static constexpr size_t kCoils = 1000;
  uint16_t holding_[kRegisters] = {};
  bool coils_[kCoils] = {};
  unsigned requests_ = 0;
};

struct Connection {
  Connection(int socket, DataModel &model)
      : fd(socket),
        session(model, 1) {
    session.SetAcceptAnyUnitId(true);  // one device behind this port, whatever unit id clients use
  }
  int fd;
  ServerSession<MbapFraming> session;
};

volatile std::sig_atomic_t g_stop = 0;

void OnSignal(int /*signal*/) {
  g_stop = 1;
}

int Listen(uint16_t port) {
  const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
  const int enable = 1;
  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_ANY);
  address.sin_port = htons(port);
  if (fd < 0 || ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &enable, sizeof(enable)) != 0 ||
      ::bind(fd, reinterpret_cast<const sockaddr *>(&address), sizeof(address)) != 0 || ::listen(fd, 16) != 0) {
    return -1;
  }
  return fd;
}

/** @brief Read what has arrived and answer every complete request in it. @return false to close the connection */
bool Serve(Connection &connection, Plant &plant) {
  uint8_t received[512];
  const ssize_t count = ::recv(connection.fd, received, sizeof(received), 0);
  if (count <= 0) {
    return false;  // closed by the client, or failed
  }
  ByteView in(received, static_cast<size_t>(count));
  uint8_t reply[MbapFraming::kMaxAduSize];
  while (const size_t size = connection.session.Process(in, reply)) {
    plant.CountRequest();
    // A reply is at most 260 bytes and the socket buffer is far larger, so this does not handle a partial send
    if (::send(connection.fd, reply, size, 0) != static_cast<ssize_t>(size)) {
      return false;
    }
  }
  return !connection.session.Failed();  // not Modbus: there is no way to find the next frame, so hang up
}

}  // namespace

int main(int argc, const char *argv[]) {
  const auto port = static_cast<uint16_t>(argc > 1 ? std::atoi(argv[1]) : 5502);
  std::signal(SIGINT, OnSignal);
  std::signal(SIGTERM, OnSignal);
  std::signal(SIGPIPE, SIG_IGN);  // a client that hangs up mid-reply must not end the server

  const int listener = Listen(port);
  if (listener < 0) {
    std::fprintf(stderr, "Cannot listen on port %u\n", static_cast<unsigned>(port));
    return 1;
  }
  std::printf("Modbus TCP server on port %u. Ctrl+C to stop.\n", static_cast<unsigned>(port));
  std::fflush(stdout);

  Plant plant;
  std::vector<std::unique_ptr<Connection>> connections;
  std::vector<pollfd> watched;

  while (g_stop == 0) {
    watched.clear();
    watched.push_back({listener, POLLIN, 0});
    for (const auto &connection : connections) {
      // cppcheck-suppress useStlAlgorithm
      watched.push_back({connection->fd, POLLIN, 0});
    }
    if (::poll(watched.data(), watched.size(), 200) <= 0) {
      continue;
    }

    // Connections first (index i - 1), backwards so that closing one does not shift those still to visit
    for (size_t i = watched.size() - 1; i >= 1; --i) {
      if (watched[i].revents != 0 && !Serve(*connections[i - 1], plant)) {
        ::close(connections[i - 1]->fd);
        connections.erase(connections.begin() + static_cast<std::ptrdiff_t>(i - 1));
      }
    }
    if ((watched[0].revents & POLLIN) != 0) {
      const int client = ::accept(listener, nullptr, nullptr);
      if (client >= 0) {
        connections.emplace_back(new Connection(client, plant));
      }
    }
  }

  for (const auto &connection : connections) {
    ::close(connection->fd);
  }
  ::close(listener);
  return 0;
}
