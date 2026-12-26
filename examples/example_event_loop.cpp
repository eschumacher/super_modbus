/**
 * @file example_event_loop.cpp
 * @brief A Modbus TCP client in an event loop: one thread, no sleeps, several requests in flight at once
 *
 * The loop waits in poll() for whichever comes first: bytes to read, or the moment the next request times out. The
 * library is told about both and calls back when a request has ended. This is the shape of a client inside any
 * reactor (epoll, asio, libuv, Qt, an RTOS queue): replace poll() with yours.
 *
 * So that the example runs on its own, the same loop also serves the other end of the connection, with a
 * ServerSession. Nothing in it is specific to that.
 *
 *   ./example_event_loop
 *
 * Uses only the portable core.
 */

#include <poll.h>
#include <stdio.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include "super_modbus/core/core.hpp"

using namespace supermb;        // NOLINT(google-build-using-namespace)
using namespace supermb::core;  // NOLINT(google-build-using-namespace)

namespace {

uint32_t NowMs() {
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  return static_cast<uint32_t>(now.tv_sec * 1000 + now.tv_nsec / 1000000);
}

/** @brief The device at the other end: 100 registers that count up. It is unit 1, and nobody is unit 9. */
class Device final : public DataModel {
 public:
  ExceptionCode ReadHoldingRegisters(uint16_t address, MutableRegisterView out) override {
    if (address + out.size() > 100) {
      return ExceptionCode::kIllegalDataAddress;
    }
    for (uint16_t i = 0; i < out.size(); ++i) {
      out.Set(i, static_cast<uint16_t>(1000 + address + i));
    }
    return ExceptionCode::kNone;
  }
};

/** @brief What the application does with Modbus: read three blocks at once, then a fourth from a silent unit. */
class Application {
 public:
  explicit Application(int fd)
      : fd_(fd),
        outstanding_(0),
        failed_(false) {
    client_.SetTimeout(200);
  }

  void Begin() {
    // Three requests go out before the first response comes back: over TCP they are matched by transaction id
    Send(Request::ReadHoldingRegisters(1, 0, 4), &OnBlock);
    Send(Request::ReadHoldingRegisters(1, 40, 2), &OnBlock);
    Send(Request::ReadHoldingRegisters(1, 99, 5), &OnBlock);  // runs past the end: the device refuses it
  }

  /** @brief Bytes have arrived. */
  void OnReadable() {
    uint8_t bytes[260];
    const ssize_t count = read(fd_, bytes, sizeof(bytes));
    if (count <= 0) {
      client_.Abort();  // the connection is gone: every outstanding request ends with kTransportError
      client_.Process(ByteView(), NowMs());
      return;
    }
    client_.Process(ByteView(bytes, static_cast<size_t>(count)), NowMs());
  }

  /** @brief The time poll() was told to wait is up. */
  void OnTimer() { client_.Process(ByteView(), NowMs()); }

  /** @brief How long poll() may wait: until the next request times out, or forever (-1) if none can. */
  int PollTimeout() const {
    uint32_t wait_ms = 0;
    return client_.NextTimeout(NowMs(), wait_ms) ? static_cast<int>(wait_ms) : -1;
  }

  bool Done() const { return outstanding_ == 0; }
  bool Failed() const { return failed_; }

 private:
  void Send(const Request &request, ReplyFunction function) {
    uint8_t frame[MbapFraming::kMaxAduSize];
    const Started started = client_.Start(request, frame, NowMs(), function, this);
    if (started.size == 0 || write(fd_, frame, started.size) != static_cast<ssize_t>(started.size)) {
      failed_ = true;
      return;
    }
    ++outstanding_;
  }

  static void OnBlock(void *context, const Reply &reply) {
    Application &self = *static_cast<Application *>(context);
    --self.outstanding_;
    if (reply.status == Status::kOk) {
      const RegisterView registers = reply.Registers();
      printf("request %u: %u registers, the first is %u\n", reply.id, registers.size(), registers[0]);
    } else if (reply.status == Status::kException) {
      printf("request %u: refused with exception %d\n", reply.id, static_cast<int>(reply.exception));
    } else {
      self.failed_ = true;
    }
    // A function may start the next request. Here: once the three are in, ask a unit that is not there.
    if (self.outstanding_ == 0) {
      self.Send(Request::ReadHoldingRegisters(9, 0, 1), &OnSilentUnit);
    }
  }

  static void OnSilentUnit(void *context, const Reply &reply) {
    Application &self = *static_cast<Application *>(context);
    --self.outstanding_;
    if (reply.status == Status::kTimeout) {
      printf("request %u: no answer within %u ms\n", reply.id, self.client_.GetTimeout());
    } else {
      self.failed_ = true;
    }
  }

  int fd_;
  Client<MbapFraming> client_;
  int outstanding_;
  bool failed_;
};

/** @brief The other end of the connection, served from the same loop. */
void ServeDevice(int fd, ServerSession<MbapFraming> &session) {
  uint8_t bytes[260];
  uint8_t response[MbapFraming::kMaxAduSize];
  const ssize_t count = read(fd, bytes, sizeof(bytes));
  if (count <= 0) {
    return;
  }
  ByteView in(bytes, static_cast<size_t>(count));
  while (const size_t size = session.Process(in, response)) {
    if (write(fd, response, size) != static_cast<ssize_t>(size)) {
      return;
    }
  }
}

}  // namespace

int main() {
  int fds[2];
  if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) != 0) {
    perror("socketpair");
    return 1;
  }
  Device device;
  ServerSession<MbapFraming> session(device, 1);
  Application application(fds[0]);
  application.Begin();

  while (!application.Done() && !application.Failed()) {
    struct pollfd watched[2] = {{fds[0], POLLIN, 0}, {fds[1], POLLIN, 0}};
    const int ready = poll(watched, 2, application.PollTimeout());
    if (ready < 0) {
      perror("poll");
      return 1;
    }
    if (ready == 0) {
      application.OnTimer();
    }
    if ((watched[1].revents & POLLIN) != 0) {
      ServeDevice(fds[1], session);
    }
    if ((watched[0].revents & (POLLIN | POLLHUP)) != 0) {
      application.OnReadable();
    }
  }
  close(fds[0]);
  close(fds[1]);
  return application.Failed() ? 1 : 0;
}
