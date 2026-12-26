/**
 * @file example_slave.cpp
 * @brief A Modbus TCP slave (server) with an application behind it: a simulated thermostat
 *
 *   ./example_slave [port]            (default 5502; 502 is the standard port but needs root)
 *
 * What a client sees:
 *
 *   holding register 0   setpoint in tenths of a degree (read/write, starts at 200 = 20.0)
 *   holding registers 1-99   free for the client to use
 *   input register 0     measured temperature in tenths of a degree
 *   input register 1     seconds since start
 *   coil 0               heating enabled (read/write)
 *   coils 1-15           free for the client to use
 *   discrete inputs 0-7  status bits; 0 = heater is on
 *
 * Try it with ./example_master tcp 127.0.0.1 5502, or with mbpoll:
 *
 *   mbpoll -m tcp -p 5502 -a 1 -0 -t 3 -r 0 -c 2 -1 127.0.0.1      # temperature, uptime
 *   mbpoll -m tcp -p 5502 -a 1 -0 -t 4 -r 0 -1 127.0.0.1 250       # setpoint 25.0
 *
 * The slave object holds the registers. The application reads what clients wrote (GetHoldingRegister, GetCoil) and
 * publishes its own values (SetInputRegister, SetDiscreteInput) between requests. One client is served at a time;
 * for many at once, see example_tcp_server.cpp.
 */

#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include "super_modbus/blocking/slave.hpp"
#include "super_modbus/transports/tcp_transport.hpp"

namespace {

volatile std::sig_atomic_t g_stop = 0;

void OnSignal(int /*signal*/) {
  g_stop = 1;
}

/** @brief The "process": a room that warms up while the heater is on and cools down otherwise. */
class Thermostat {
 public:
  explicit Thermostat(supermb::TcpSlave &slave)
      : slave_(slave) {
    slave_.AddHoldingRegisters({0, 100});
    slave_.AddInputRegisters({0, 2});
    slave_.AddCoils({0, 16});
    slave_.AddDiscreteInputs({0, 8});
    slave_.SetHoldingRegister(0, 200);
    slave_.SetCoil(0, true);
    Publish();
  }

  /** @brief Advance the simulation; call regularly. */
  void Step() {
    const auto now = std::chrono::steady_clock::now();
    if (now - last_step_ < std::chrono::milliseconds(100)) {
      return;
    }
    last_step_ = now;

    // What the client asked for
    const int setpoint = slave_.GetHoldingRegister(0).value_or(0);
    const bool enabled = slave_.GetCoil(0).value_or(false);

    // Switch with a little hysteresis, then let the room follow
    if (!enabled || temperature_ > setpoint + 2) {
      heating_ = false;
    } else if (temperature_ < setpoint - 2) {
      heating_ = true;
    }
    temperature_ += heating_ ? 1 : -1;
    if (temperature_ < 150) {
      temperature_ = 150;  // the room does not get colder than 15.0
    }
    Publish();
  }

 private:
  void Publish() {
    const auto uptime = std::chrono::duration_cast<std::chrono::seconds>(last_step_ - started_).count();
    slave_.SetInputRegister(0, static_cast<uint16_t>(temperature_));
    slave_.SetInputRegister(1, static_cast<uint16_t>(uptime));
    slave_.SetDiscreteInput(0, heating_);
  }

  supermb::TcpSlave &slave_;
  int temperature_{180};
  bool heating_{false};
  std::chrono::steady_clock::time_point started_{std::chrono::steady_clock::now()};
  std::chrono::steady_clock::time_point last_step_{started_};
};

}  // namespace

int main(int argc, const char *argv[]) {
  const auto port = static_cast<uint16_t>(argc > 1 ? std::atoi(argv[1]) : 5502);
  std::signal(SIGINT, OnSignal);
  std::signal(SIGTERM, OnSignal);

  supermb::TcpListener listener("0.0.0.0", port);
  if (!listener.IsOpen()) {
    std::cerr << "Cannot listen on port " << port << "\n";
    return 1;
  }

  supermb::TcpSlave slave(1);
  slave.SetAcceptAnyUnitId(true);  // there is one device behind this port, whatever unit id a client is set to
  // What the device answers when a client asks what it is (function code 43/14)
  slave.SetDeviceIdentification(supermb::core::device_id::kVendorName, "Super Modbus");
  slave.SetDeviceIdentification(supermb::core::device_id::kProductCode, "THERMO-1");
  slave.SetDeviceIdentification(supermb::core::device_id::kMajorMinorRevision, "1.0");
  slave.SetDeviceIdentification(supermb::core::device_id::kProductName, "Example thermostat");
  Thermostat thermostat(slave);
  std::cout << "Thermostat listening on port " << port << ". Ctrl+C to stop." << std::endl;

  while (g_stop == 0) {
    thermostat.Step();

    // Wait up to 50 ms for a client, so the simulation keeps running while nobody is connected
    supermb::TcpTransport client = listener.Accept(50);
    if (!client.IsOpen()) {
      continue;
    }
    std::cout << "Client connected" << std::endl;

    while (g_stop == 0 && client.IsOpen()) {
      // Serve a request if one arrives within 2 ms, then give the application its turn. The wait is in the socket:
      // a request is answered the moment it arrives, not at the next tick
      slave.Poll(client, 2);
      thermostat.Step();
    }
    std::cout << "Client disconnected" << std::endl;
  }

  return 0;
}
