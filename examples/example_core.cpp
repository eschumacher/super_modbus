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

static Status Transact(ClientSession<Framing> &client, ServerSession<Framing> &server, ByteView request_pdu) {
  static uint16_t transaction_id = 0;
  uint32_t now_ms = 0;
  uint8_t wire[Framing::kMaxAduSize];
  uint8_t reply[Framing::kMaxAduSize];

  const size_t request_size = client.Begin(Adu(1, ++transaction_id, request_pdu), wire, now_ms, 1000);

  // The server may receive any number of bytes at a time; here, one
  size_t reply_size = 0;
  for (size_t i = 0; i < request_size; ++i) {
    ByteView received(&wire[i], 1);
    reply_size += server.Process(received, reply);
  }

  ByteView received(reply, reply_size);
  while (client.Poll(received, now_ms) == Status::kPending) {
    ++now_ms;  // nothing more to receive: let time pass until the timeout
  }
  return client.GetStatus();
}

int main() {
  Thermostat thermostat;
  ServerSession<Framing> server(thermostat, 1);
  ClientSession<Framing> client;
  uint8_t pdu[kMaxPduSize];

  size_t size = BuildWriteSingleRegister(0, 215, ByteOrder::BigEndian, pdu);
  if (Transact(client, server, ByteView(pdu, size)) != Status::kOk) {
    return 1;
  }

  RegisterView registers;
  size = BuildReadRequest(FunctionCode::kReadHR, 0, 2, ByteOrder::BigEndian, pdu);
  if (Transact(client, server, ByteView(pdu, size)) != Status::kOk ||
      ParseRegisters(client.Response(), 2, ByteOrder::BigEndian, registers) != Status::kOk) {
    return 1;
  }
  printf("setpoint %d, temperature %d\n", registers[0], registers[1]);

  size = BuildWriteSingleRegister(0, 999, ByteOrder::BigEndian, pdu);
  if (Transact(client, server, ByteView(pdu, size)) != Status::kException) {
    return 1;
  }
  printf("setpoint 999 refused with exception %d\n", static_cast<int>(client.Exception()));
  return 0;
}
