/**
 * @file example_core.cpp
 * @brief Modbus with only the portable core: C++11, no heap, no exceptions, no threads, no transport classes
 *
 * A server and a client talk to each other through two byte buffers. On real hardware the bytes would go through a
 * UART, a socket, a radio, ... and `now_ms` would come from your tick counter. Nothing else changes.
 */

#include <stdio.h>
#include "super_modbus/core/core.hpp"

using namespace supermb;        // NOLINT(google-build-using-namespace)
using namespace supermb::core;  // NOLINT(google-build-using-namespace)

// Your application's data, wherever it lives. Implement only the handlers you need.
class Thermostat final : public DataModel {
 public:
  ExceptionCode ReadHoldingRegisters(uint16_t address, MutableRegisterView out) override {
    if (address + out.size() > 2) {
      return ExceptionCode::kIllegalDataAddress;
    }
    for (uint16_t i = 0; i < out.size(); ++i) {
      out.Set(i, address + i == 0 ? setpoint_ : temperature_);
    }
    return ExceptionCode::kNone;
  }

  ExceptionCode WriteHoldingRegisters(uint16_t address, RegisterView values) override {
    if (address != 0 || values.size() != 1) {
      return ExceptionCode::kIllegalDataAddress;  // the temperature is read-only
    }
    if (values[0] > 300) {
      return ExceptionCode::kIllegalDataValue;
    }
    setpoint_ = values[0];
    return ExceptionCode::kNone;
  }

 private:
  uint16_t setpoint_ = 200;     // register 0, in 0.1 degrees
  uint16_t temperature_ = 187;  // register 1
};

// Swap RtuFraming for AsciiFraming or MbapFraming (TCP, UDP) here; the rest stays the same.
typedef RtuFraming Framing;

// Carries one request to the server and its response back. The client never waits: it is told what arrived and what
// time it is, and says how the request ended.
static Reply Transact(Client<Framing> &client, ServerSession<Framing> &server, const Request &request) {
  uint32_t now_ms = 0;
  uint8_t wire[Framing::kMaxAduSize];
  uint8_t response[Framing::kMaxAduSize];
  Reply reply;

  const Started started = client.Start(request, wire, now_ms);
  if (started.size == 0) {
    reply.status = started.status;  // the request breaks a protocol limit, or another one is still outstanding
    return reply;
  }

  // The server may receive any number of bytes at a time; here, one
  size_t response_size = 0;
  for (size_t i = 0; i < started.size; ++i) {
    ByteView received(&wire[i], 1);
    response_size += server.Process(received, response);
  }

  ByteView received(response, response_size);
  while (!client.Poll(received, now_ms, reply)) {
    ++now_ms;  // nothing more to receive: let time pass until the timeout
  }
  return reply;  // its views point into the client, and are valid until the client is used again
}

int main() {
  Thermostat thermostat;
  ServerSession<Framing> server(thermostat, 1);
  Client<Framing> client;

  if (Transact(client, server, Request::WriteSingleRegister(1, 0, 215)).status != Status::kOk) {
    return 1;
  }

  Reply reply = Transact(client, server, Request::ReadHoldingRegisters(1, 0, 2));
  if (reply.status != Status::kOk) {
    return 1;
  }
  printf("setpoint %d, temperature %d\n", reply.Registers()[0], reply.Registers()[1]);

  reply = Transact(client, server, Request::WriteSingleRegister(1, 0, 999));
  if (reply.status != Status::kException) {
    return 1;
  }
  printf("setpoint 999 refused with exception %d\n", static_cast<int>(reply.exception));
  return 0;
}
