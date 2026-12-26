/**
 * @file example_gateway.cpp
 * @brief A Modbus TCP to RTU gateway: TCP clients reach the devices on a serial line
 *
 *   ./example_gateway /dev/ttyUSB0 19200 [tcp-port, default 1502]
 *   ./example_gateway                       # shows itself at work, with a simulated line and a client of its own
 *
 * Each request a TCP client sends is passed on to the serial line, to the unit its header names, and the device's
 * answer goes back to that client under the transaction id it used. A serial line carries one request at a time, so
 * requests wait in a queue; TCP clients may send several at once, and there may be many clients. A device that
 * does not answer in time is reported with exception 0x0B ("gateway target device failed to respond"), a full
 * queue with 0x06 ("busy"). Unit 0 is a broadcast: it is passed on, and nobody answers it.
 *
 * Everything runs in one thread that sleeps in poll() until there is something to do: bytes from a client or
 * from the line, a new client, or the moment the request on the line has waited long enough. Nothing blocks and
 * nothing is polled at intervals, so a response is passed on the moment its last byte arrives.
 *
 * The Modbus in it is the event-driven core: an MbapFraming::Decoder per TCP client takes requests apart, and one
 * core::Client<RtuFraming> owns the serial line. The gateway never looks inside a request, so it passes on
 * function codes it has never heard of. Sockets and the serial port are the library's transports, read with
 * timeout 0 ("what is there, without waiting") and watched through their handles.
 */

#include <fcntl.h>
#include <poll.h>
#include <stdlib.h>
#include <unistd.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <deque>
#include <string>
#include <utility>
#include <vector>
#include "super_modbus/core/core.hpp"
#include "super_modbus/transports/serial_transport.hpp"
#include "super_modbus/transports/tcp_transport.hpp"

using namespace supermb;        // NOLINT(google-build-using-namespace)
using namespace supermb::core;  // NOLINT(google-build-using-namespace)

namespace {

uint32_t NowMs() {
  const auto now = std::chrono::steady_clock::now().time_since_epoch();
  return static_cast<uint32_t>(std::chrono::duration_cast<std::chrono::milliseconds>(now).count());
}

void Watch(std::vector<pollfd> &watched, std::intptr_t handle) {
  if (handle != -1) {
    watched.push_back({static_cast<int>(handle), POLLIN, 0});
  }
}

class Gateway {
 public:
  /**
   * @param line The serial line, already open
   * @param response_timeout_ms How long a device on the line has to answer
   */
  Gateway(SerialTransport &line, uint16_t tcp_port, uint32_t response_timeout_ms)
      : line_(line),
        listener_("0.0.0.0", tcp_port) {
    rtu_.SetTimeout(response_timeout_ms);
  }

  bool IsOpen() const { return listener_.IsOpen() && line_.IsOpen(); }
  uint16_t Port() const { return listener_.Port(); }

  /** @brief Add what the gateway waits for to the list poll() is given. */
  void Watch(std::vector<pollfd> &watched) const {
    ::Watch(watched, listener_.Handle());
    ::Watch(watched, line_.Handle());
    for (const Connection &connection : connections_) {
      ::Watch(watched, connection.socket.Handle());
    }
  }

  /** @brief How long poll() may wait: until the request on the line times out, or forever (-1) if there is none. */
  int PollTimeout() const {
    uint32_t wait_ms = 0;
    return rtu_.NextTimeout(NowMs(), wait_ms) ? static_cast<int>(wait_ms) : -1;
  }

  /** @brief Do everything that can be done without waiting. Call it whenever poll() returns. */
  void Run() {
    AcceptClients();
    for (Connection &connection : connections_) {
      ReadRequests(connection);
    }
    ReadLine();
    StartNext();
  }

 private:
  static constexpr size_t kMaxClients = 16;
  static constexpr size_t kMaxQueued = 32;

  struct Connection {
    TcpTransport socket;
    MbapFraming::Decoder decoder{Direction::kRequest};
    unsigned generation{0};  // tells a client from the one that had its place before
  };

  /** @brief A request on its way to the line, with what is needed to send the answer back. */
  struct Job {
    size_t connection{0};
    unsigned generation{0};
    uint16_t transaction_id{0};
    uint8_t unit_id{0};
    std::array<uint8_t, kMaxPduSize> pdu{};
    size_t size{0};
  };

  void AcceptClients() {
    for (;;) {
      TcpTransport client = listener_.Accept(0);
      if (!client.IsOpen()) {
        return;
      }
      client.SetWriteTimeout(100);  // a client that does not take its responses does not hold up the others
      const auto place = std::find_if(connections_.begin(), connections_.end(),
                                      [](const Connection &connection) { return !connection.socket.IsOpen(); });
      if (place != connections_.end()) {
        place->socket = std::move(client);
        place->decoder.Reset();
        ++place->generation;
      }
      // With no place left, `client` goes out of scope here, which closes the connection
    }
  }

  void ReadRequests(Connection &connection) {
    uint8_t bytes[512];
    while (connection.socket.IsOpen()) {
      // Until there is nothing more: the transport may hold bytes that the socket no longer reports
      const int count = connection.socket.Read(bytes, 0);
      if (count <= 0) {
        return;  // nothing more for now. If the client has left, Read() has closed the socket.
      }
      ByteView in(bytes, static_cast<size_t>(count));
      while (connection.decoder.Next(in)) {
        Accept(connection, connection.decoder.Frame());
      }
      if (connection.decoder.Failed()) {
        connection.socket.Close();  // whatever this client speaks, it is not Modbus TCP
      }
    }
  }

  void Accept(const Connection &connection, const Adu &request) {
    Job job;
    job.connection = static_cast<size_t>(&connection - connections_.data());
    job.generation = connection.generation;
    job.transaction_id = request.transaction_id;
    job.unit_id = request.unit_id;
    job.size = request.pdu.size();
    std::memcpy(job.pdu.data(), request.pdu.data(), job.size);
    if (queue_.size() >= kMaxQueued) {
      Refuse(job, ExceptionCode::kServerDeviceBusy);
      return;
    }
    queue_.push_back(job);
  }

  void ReadLine() {
    uint8_t bytes[256];
    for (;;) {
      const int count = line_.Read(bytes, 0);
      if (count <= 0) {
        break;
      }
      rtu_.Process(ByteView(bytes, static_cast<size_t>(count)), NowMs());  // calls OnReply() with a whole response
    }
    rtu_.Process(ByteView(), NowMs());  // and with a timeout, if the time is up
  }

  /** @brief Put the request at the head of the queue on the line, if the line is free. */
  void StartNext() {
    while (!on_line_ && !queue_.empty()) {
      const Job &job = queue_.front();
      uint8_t frame[RtuFraming::kMaxAduSize];
      const Started started =
          rtu_.Start(Request::Pdu(job.unit_id, ByteView(job.pdu.data(), job.size)), frame, NowMs(), &OnReply, this);
      if (started.size == 0) {
        Refuse(job, ExceptionCode::kGatewayPathUnavailable);
        queue_.pop_front();
        continue;
      }
      on_line_ = true;
      if (line_.Write(ByteView(frame, started.size)) != static_cast<int>(started.size)) {
        rtu_.Abort();  // ends the request through OnReply(), like a device that does not answer
      }
      // A broadcast, which nobody answers, and a request that could not be written end right here
      rtu_.Process(ByteView(), NowMs());
    }
  }

  static void OnReply(void *context, const Reply &reply) { static_cast<Gateway *>(context)->Finish(reply); }

  /** @brief The request on the line has ended: tell the client that sent it. */
  void Finish(const Reply &reply) {
    const Job job = queue_.front();
    queue_.pop_front();
    on_line_ = false;
    if (reply.status == Status::kOk || reply.status == Status::kException) {
      if (!reply.pdu.empty()) {   // empty: it was a broadcast
        Respond(job, reply.pdu);  // an exception from the device goes back as it came
      }
    } else {
      Refuse(job, ExceptionCode::kGatewayTargetDeviceFailedToRespond);
    }
  }

  void Refuse(const Job &job, ExceptionCode code) {
    uint8_t pdu[2];
    Respond(job, ByteView(pdu, BuildException(job.pdu[0], code, pdu)));
  }

  void Respond(const Job &job, ByteView pdu) {
    Connection &connection = connections_[job.connection];
    if (!connection.socket.IsOpen() || connection.generation != job.generation) {
      return;  // the client has left in the meantime
    }
    uint8_t frame[MbapFraming::kMaxAduSize];
    const size_t size = MbapFraming::Encode(Adu(job.unit_id, job.transaction_id, pdu), frame);
    (void)connection.socket.Write(ByteView(frame, size));  // on failure the transport closes the connection
  }

  SerialTransport &line_;
  TcpListener listener_;
  Client<RtuFraming> rtu_;
  std::array<Connection, kMaxClients> connections_;
  std::deque<Job> queue_;  // the first is the one on the line, if on_line_
  bool on_line_{false};
};

volatile std::sig_atomic_t g_stop = 0;

void OnSignal(int /*signal*/) {
  g_stop = 1;
}

int RunGateway(const char *port, uint32_t baud_rate, uint16_t tcp_port) {
  SerialTransport line(port, baud_rate);  // 8 data bits, even parity, 1 stop bit
  Gateway gateway(line, tcp_port, 1000);
  if (!gateway.IsOpen()) {
    fprintf(stderr, "Cannot open %s or listen on port %u\n", port, tcp_port);
    return 1;
  }
  printf("Modbus TCP port %u <-> %s at %u baud. Ctrl+C to stop.\n", gateway.Port(), port, baud_rate);
  fflush(stdout);
  std::signal(SIGINT, OnSignal);
  std::signal(SIGTERM, OnSignal);
  std::vector<pollfd> watched;
  while (g_stop == 0 && line.IsOpen()) {
    watched.clear();
    gateway.Watch(watched);
    (void)poll(watched.data(), watched.size(), gateway.PollTimeout());
    gateway.Run();
  }
  return 0;
}

// ---------------------------------------------------------------------------------------------------------------------
// From here on: what the example needs to show the gateway at work without hardware. A pseudo-terminal stands in for
// the serial line, with one simulated device on it, and a TCP client sends requests through the gateway.
// ---------------------------------------------------------------------------------------------------------------------

/** @brief The device on the line: unit 1, with 20 holding registers and a name. */
class Device final : public DataModel {
 public:
  ExceptionCode ReadHoldingRegisters(uint16_t address, MutableRegisterView out) override {
    if (address + out.size() > registers_.size()) {
      return ExceptionCode::kIllegalDataAddress;
    }
    for (size_t i = 0; i < out.size(); ++i) {
      out.Set(i, registers_[address + i]);
    }
    return ExceptionCode::kNone;
  }
  ExceptionCode WriteHoldingRegisters(uint16_t address, RegisterView values) override {
    if (address + values.size() > registers_.size()) {
      return ExceptionCode::kIllegalDataAddress;
    }
    for (size_t i = 0; i < values.size(); ++i) {
      registers_[address + i] = values[i];
    }
    return ExceptionCode::kNone;
  }
  ExceptionCode ReadDeviceIdObject(uint8_t object_id, ByteView &value) override {
    switch (object_id) {
      case device_id::kVendorName:
        value = DeviceIdText("Example Works");
        return ExceptionCode::kNone;
      case device_id::kProductCode:
        value = DeviceIdText("FLOW-20");
        return ExceptionCode::kNone;
      case device_id::kMajorMinorRevision:
        value = DeviceIdText("1.4");
        return ExceptionCode::kNone;
      default:
        return ExceptionCode::kIllegalDataAddress;
    }
  }

 private:
  std::array<uint16_t, 20> registers_{{100, 101, 102, 103}};
};

/** @brief Answer what has arrived for the device at its end of the line. */
void ServeDevice(int fd, ServerSession<RtuFraming> &session) {
  uint8_t bytes[256];
  uint8_t response[RtuFraming::kMaxAduSize];
  const ssize_t count = read(fd, bytes, sizeof(bytes));
  if (count <= 0) {
    return;
  }
  ByteView in(bytes, static_cast<size_t>(count));
  for (size_t size = session.Process(in, response); size != 0; size = session.Process(in, response)) {
    (void)!write(fd, response, size);
  }
}

/** @brief The TCP client: sends four requests at once and checks what comes back. */
class Demo {
 public:
  explicit Demo(uint16_t port)
      : socket_(TcpTransport::Connect("127.0.0.1", port)) {
    client_.SetTimeout(3000);
    // All four go out before the first answer is back. The gateway puts them on the line one after the other.
    Send(Request::ReadHoldingRegisters(1, 0, 4), &OnRegisters);
    Send(Request::WriteSingleRegister(1, 10, 1234), &OnWritten);
    Send(Request::ReadDeviceIdentification(1), &OnIdentification);
    Send(Request::ReadHoldingRegisters(9, 0, 1), &OnNobody);  // there is no unit 9 on the line
  }

  std::intptr_t Handle() const { return socket_.Handle(); }
  bool Done() const { return outstanding_ == 0; }
  bool Failed() const { return failed_; }

  void Run() {
    uint8_t bytes[512];
    for (int count = socket_.Read(bytes, 0); count > 0; count = socket_.Read(bytes, 0)) {
      client_.Process(ByteView(bytes, static_cast<size_t>(count)), NowMs());
    }
    client_.Process(ByteView(), NowMs());
    failed_ = failed_ || !socket_.IsOpen();
  }

 private:
  void Send(const Request &request, ReplyFunction function) {
    uint8_t frame[MbapFraming::kMaxAduSize];
    const Started started = client_.Start(request, frame, NowMs(), function, this);
    if (started.size == 0 || socket_.Write(ByteView(frame, started.size)) != static_cast<int>(started.size)) {
      failed_ = true;
      return;
    }
    ++outstanding_;
  }

  /** @brief Count the reply in and say whether it ended as it should. */
  bool Ended(const Reply &reply, Status expected) {
    --outstanding_;
    failed_ = failed_ || reply.status != expected;
    return reply.status == expected;
  }

  static void OnRegisters(void *context, const Reply &reply) {
    if (static_cast<Demo *>(context)->Ended(reply, Status::kOk)) {
      const RegisterView registers = reply.Registers();
      printf("unit 1, registers 0-3: %u %u %u %u\n", registers[0], registers[1], registers[2], registers[3]);
    }
  }
  static void OnWritten(void *context, const Reply &reply) {
    if (static_cast<Demo *>(context)->Ended(reply, Status::kOk)) {
      printf("unit 1, register 10 written\n");
    }
  }
  static void OnIdentification(void *context, const Reply &reply) {
    if (static_cast<Demo *>(context)->Ended(reply, Status::kOk)) {
      DeviceId id = reply.DeviceId();
      uint8_t object_id = 0;
      ByteView value;
      while (id.Next(object_id, value)) {
        printf("unit 1, identification object %u: %.*s\n", object_id, static_cast<int>(value.size()),
               reinterpret_cast<const char *>(value.data()));
      }
    }
  }
  static void OnNobody(void *context, const Reply &reply) {
    Demo &self = *static_cast<Demo *>(context);
    if (self.Ended(reply, Status::kException)) {
      printf("unit 9: exception 0x%02X from the gateway, as nobody answered on the line\n",
             static_cast<unsigned>(reply.exception));
      self.failed_ = self.failed_ || reply.exception != ExceptionCode::kGatewayTargetDeviceFailedToRespond;
    }
  }

  TcpTransport socket_;
  Client<MbapFraming> client_;
  int outstanding_{0};
  bool failed_{false};
};

int RunDemo() {
  // A pseudo-terminal: what is written at one end can be read at the other, like a cable
  const int device_end = posix_openpt(O_RDWR | O_NOCTTY | O_NONBLOCK);
  if (device_end < 0 || grantpt(device_end) != 0 || unlockpt(device_end) != 0) {
    fprintf(stderr, "No pseudo-terminal to be had\n");
    return 1;
  }
  SerialTransport line(ptsname(device_end), 19200);
  Gateway gateway(line, 0, 200);  // any free port; devices get 200 ms to answer
  if (!gateway.IsOpen()) {
    fprintf(stderr, "Cannot open the line or a TCP port\n");
    return 1;
  }
  Device device;
  ServerSession<RtuFraming> session(device, 1);
  Demo demo(gateway.Port());

  std::vector<pollfd> watched;
  const uint32_t start = NowMs();
  while (!demo.Done() && !demo.Failed() && NowMs() - start < 10000) {
    watched.clear();
    gateway.Watch(watched);
    Watch(watched, device_end);
    Watch(watched, demo.Handle());
    const int wait = gateway.PollTimeout();
    (void)poll(watched.data(), watched.size(), wait < 0 ? 1000 : wait);
    ServeDevice(device_end, session);
    gateway.Run();
    demo.Run();
  }
  close(device_end);
  if (!demo.Done() || demo.Failed()) {
    fprintf(stderr, "The demonstration did not end as it should\n");
    return 1;
  }
  printf("Four requests from one TCP client, one serial line, no thread and no sleep.\n");
  return 0;
}

}  // namespace

int main(int argc, const char *argv[]) {
  if (argc == 1) {
    return RunDemo();
  }
  if (argc < 3) {
    fprintf(stderr, "Usage: %s [<serial port> <baud rate> [tcp port]]\n", argv[0]);
    return 2;
  }
  return RunGateway(argv[1], static_cast<uint32_t>(atoi(argv[2])),
                    static_cast<uint16_t>(argc > 3 ? atoi(argv[3]) : 1502));
}
