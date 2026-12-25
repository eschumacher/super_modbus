/**
 * @file example_master.cpp
 * @brief A Modbus master (client) that talks to a real device, over TCP or a serial line
 *
 *   ./example_master tcp <address> <port> [unit_id]         e.g. tcp 127.0.0.1 5502 1
 *   ./example_master rtu <device> <baud_rate> [unit_id]     e.g. rtu /dev/ttyUSB0 19200 1
 *
 * It writes holding registers 0 and 10-13 and coils 0-4, so point it at a device where that is harmless:
 * ./example_slave is one, and so is any Modbus simulator. It exits with 0 if every step did what it should.
 *
 * The typed operations are the same for every protocol (they live in supermb::MasterBase), so everything after the
 * choice of transport is written once.
 */

#include <array>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <vector>
#include "super_modbus/rtu/rtu_master.hpp"
#include "super_modbus/tcp/tcp_master.hpp"
#include "super_modbus/transport/serial_transport.hpp"
#include "super_modbus/transport/tcp_transport.hpp"

namespace {

int g_failures = 0;

/** @brief Say how a call ended. Every call returns a Result, which holds the value or the reason there is none. */
std::string Explain(const supermb::Result<void> &result) {
  using supermb::core::Status;
  switch (result.status()) {
    case Status::kOk:
      return "ok";
    case Status::kTimeout:
      return "no response (timeout)";
    case Status::kException:
      return "the device answered with exception " + std::to_string(static_cast<int>(result.exception()));
    case Status::kInvalidArgument:
      return "the request cannot be expressed in Modbus";
    case Status::kMalformedResponse:
      return "the response does not match the request";
    case Status::kFramingError:
      return "what arrived is not Modbus";
    case Status::kTransportError:
      return "the transport failed";
    default:
      return "failed";
  }
}

void Report(const std::string &step, bool ok, const supermb::Result<void> &result) {
  std::cout << (ok ? "  ok    " : "  FAIL  ") << step;
  if (!ok) {
    std::cout << ": " << (result ? "unexpected value" : Explain(result));
    ++g_failures;
  }
  std::cout << "\n";
}

void Report(const std::string &step, const supermb::Result<void> &result) {
  Report(step, result.ok(), result);
}

int Run(supermb::MasterBase &master, uint8_t unit) {
  master.SetTimeout(1000);  // milliseconds to wait for each response
  master.SetRetries(1);     // ask once more if a response is lost or garbled

  // Read-only data
  const auto inputs = master.ReadInputRegisters(unit, 0, 2);
  Report("read input registers 0-1", inputs);
  if (inputs) {
    std::cout << "        " << (*inputs)[0] << ", " << (*inputs)[1] << "\n";
  }
  Report("read discrete inputs 0-7", master.ReadDiscreteInputs(unit, 0, 8));

  // One register
  Report("write holding register 0 = 215", master.WriteSingleRegister(unit, 0, 215));
  const auto setpoint = master.ReadHoldingRegisters(unit, 0, 1);
  Report("read it back", setpoint == std::vector<uint16_t>{215}, setpoint);

  // Several registers in one request
  const std::array<uint16_t, 4> values{0x1234, 0x5678, 0x9ABC, 0xDEF0};
  Report("write holding registers 10-13", master.WriteMultipleRegisters(unit, 10, values));
  const auto read_back = master.ReadHoldingRegisters(unit, 10, 4);
  Report("read them back", read_back == std::vector<uint16_t>(values.begin(), values.end()), read_back);

  // Change some bits of a register without a read-modify-write on this side: keep the low byte, set the high to 0xAB
  Report("mask write register 10", master.MaskWriteRegister(unit, 10, 0x00FF, 0xAB00));
  const auto masked = master.ReadHoldingRegisters(unit, 10, 1);
  Report("read it back", masked == std::vector<uint16_t>{0xAB34}, masked);

  // Write and read in one round trip; the device writes first
  const std::array<uint16_t, 2> pair{1, 2};
  const auto combined = master.ReadWriteMultipleRegisters(unit, 10, 4, 12, pair);
  Report("write registers 12-13 and read 10-13 in one request", combined == std::vector<uint16_t>{0xAB34, 0x5678, 1, 2},
         combined);

  // Coils
  Report("write coil 0 on", master.WriteSingleCoil(unit, 0, true));
  const std::array<bool, 4> pattern{true, false, true, true};
  Report("write coils 1-4", master.WriteMultipleCoils(unit, 1, pattern));
  const auto coils = master.ReadCoils(unit, 0, 5);
  Report("read coils 0-4", coils == std::vector<bool>{true, true, false, true, true}, coils);

  // A device says no with an exception, which is not the same as not answering
  const auto missing = master.ReadHoldingRegisters(unit, 60000, 1);
  const bool refused = missing.status() == supermb::core::Status::kException;
  std::cout << (refused ? "  ok    " : "  FAIL  ")
            << "read holding register 60000, which should not exist: " << Explain(missing) << "\n";
  g_failures += refused ? 0 : 1;

  // And some requests never leave: Modbus cannot carry more than 125 registers in one response
  const auto too_many = master.ReadHoldingRegisters(unit, 0, 126);
  Report("refuse to ask for 126 registers at once", too_many.status() == supermb::core::Status::kInvalidArgument,
         too_many);

  std::cout << (g_failures == 0 ? "\nAll steps passed.\n" : "\nSome steps failed.\n");
  return g_failures == 0 ? 0 : 1;
}

int Usage(const char *program) {
  std::cerr << "Usage: " << program << " tcp <address> <port> [unit_id]\n"
            << "       " << program << " rtu <device> <baud_rate> [unit_id]\n";
  return 2;
}

}  // namespace

int main(int argc, const char *argv[]) {
  if (argc < 4) {
    return Usage(argv[0]);
  }
  const std::string mode = argv[1];
  const auto unit = static_cast<uint8_t>(argc > 4 ? std::atoi(argv[4]) : 1);

  if (mode == "tcp") {
    supermb::TcpTransport transport =
        supermb::TcpTransport::Connect(argv[2], static_cast<uint16_t>(std::atoi(argv[3])));
    if (!transport.IsOpen()) {
      std::cerr << "Cannot connect to " << argv[2] << ":" << argv[3] << "\n";
      return 2;
    }
    supermb::TcpMaster master(transport);
    std::cout << "Modbus TCP, " << argv[2] << ":" << argv[3] << ", unit " << static_cast<int>(unit) << "\n";
    return Run(master, unit);
  }
  if (mode == "rtu") {
    supermb::SerialTransport transport(argv[2], static_cast<uint32_t>(std::atoi(argv[3])));
    if (!transport.IsOpen()) {
      std::cerr << "Cannot open " << argv[2] << "\n";
      return 2;
    }
    supermb::RtuMaster master(transport);
    std::cout << "Modbus RTU, " << argv[2] << " at " << argv[3] << " baud, unit " << static_cast<int>(unit) << "\n";
    return Run(master, unit);
  }
  return Usage(argv[0]);
}
