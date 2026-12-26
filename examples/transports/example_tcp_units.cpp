/**
 * @file example_tcp_units.cpp
 * @brief Several devices behind one address, and a server that knows who is asking
 *
 *   ./example_tcp_units [port]     a server until Ctrl+C
 *   ./example_tcp_units            shows itself at work, with a client of its own
 *
 * A pump (unit 1) and a tank (unit 2) answer on one port, each with registers of its own, as the devices behind a
 * gateway or the parts of one machine do. Every request is printed with the client that sent it. Reading is for
 * everyone; writing is for clients on this machine only, and the others get an exception. A request for a unit
 * that is not here is answered with exception 0x0A, as a gateway reports a path it does not have. Try it with
 *
 *   mbpoll -m tcp -a 2 -0 -r 0 -c 2 -1 -p 5502 127.0.0.1
 *
 * The server waits without a time limit and is stopped by Wake(): from the signal handler on Ctrl+C, and from
 * another thread when it shows itself.
 */

#include <atomic>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include "super_modbus/transports.hpp"

namespace {

std::atomic<bool> g_stop{false};
supermb::TcpServer *g_server = nullptr;

void OnSignal(int /*signal*/) {
  g_stop = true;
  if (g_server != nullptr) {
    (void)g_server->Wake();  // ends the wait in Poll(), whichever thread is in it
  }
}

bool IsThisMachine(const char *address) {
  return std::strcmp(address, "127.0.0.1") == 0 || std::strcmp(address, "::1") == 0;
}

bool OnConnect(void * /*context*/, const supermb::TcpClient &client) {
  (void)std::printf("client %u connected from %s port %u\n", static_cast<unsigned>(client.id), client.address,
                    static_cast<unsigned>(client.port));
  return true;  // false would turn it away
}

void OnDisconnect(void * /*context*/, const supermb::TcpClient &client, supermb::TcpDisconnect /*why*/) {
  (void)std::printf("client %u is gone\n", static_cast<unsigned>(client.id));
}

/** @brief Asked about every request before a unit sees it. */
supermb::core::RequestDecision OnRequest(void * /*context*/, const supermb::TcpRequest &request) {
  using supermb::core::RequestDecision;
  (void)std::printf("client %u asks unit %u for function %u\n", static_cast<unsigned>(request.client.id),
                    static_cast<unsigned>(request.unit_id), static_cast<unsigned>(request.function_code));
  if (!request.known) {
    return RequestDecision::Refuse(supermb::ExceptionCode::kGatewayPathUnavailable);
  }
  const bool is_write = request.function_code == 5 || request.function_code == 6 || request.function_code == 15 ||
                        request.function_code == 16 || request.function_code == 22 || request.function_code == 23;
  if (is_write && !IsThisMachine(request.client.address)) {
    return RequestDecision::Refuse(supermb::ExceptionCode::kIllegalFunction);
  }
  return RequestDecision::Execute();
}

/** @brief What a client sees of the two units. @return false if anything is not as it should be */
bool AskAsAClient(uint16_t port) {
  supermb::TcpTransport transport = supermb::TcpTransport::Connect("127.0.0.1", port, 3000);
  supermb::TcpMaster master(transport);
  master.SetTimeout(3000);
  bool ok = true;
  for (const uint8_t unit : {uint8_t{1}, uint8_t{2}}) {
    const auto values = master.ReadHoldingRegisters(unit, 0, 2);
    ok = ok && values && values->size() == 2;
    if (values) {
      (void)std::printf("  unit %u: registers 0 and 1 hold %u and %u\n", static_cast<unsigned>(unit),
                        static_cast<unsigned>((*values)[0]), static_cast<unsigned>((*values)[1]));
    }
  }
  ok = ok && master.WriteSingleRegister(2, 1, 750);
  const auto level = master.ReadHoldingRegisters(2, 1, 1);
  const auto pump = master.ReadHoldingRegisters(1, 1, 1);
  ok = ok && level && (*level)[0] == 750 && pump && (*pump)[0] != 750;
  (void)std::printf("  wrote 750 to register 1 of unit 2: it holds %u, and unit 1 still holds %u\n",
                    static_cast<unsigned>(level ? (*level)[0] : 0U), static_cast<unsigned>(pump ? (*pump)[0] : 0U));
  const auto absent = master.ReadHoldingRegisters(9, 0, 1);
  ok = ok && absent.status() == supermb::core::Status::kException &&
       absent.exception() == supermb::ExceptionCode::kGatewayPathUnavailable;
  (void)std::printf("  unit 9, which is not here: %s\n",
                    absent.status() == supermb::core::Status::kException ? "an exception" : "no exception");
  return ok;
}

}  // namespace

int main(int argc, const char *argv[]) {
  const bool show = argc < 2;
  const auto port = static_cast<uint16_t>(show ? 0 : std::atoi(argv[1]));

  // Two devices with their own values at the same addresses
  supermb::TcpSlave pump(1);
  pump.AddHoldingRegisters({0, 100});
  (void)pump.SetHoldingRegister(0, 1);     // running
  (void)pump.SetHoldingRegister(1, 1450);  // rpm
  supermb::TcpSlave tank(2);
  tank.AddHoldingRegisters({0, 100});
  (void)tank.SetHoldingRegister(0, 0);    // no alarm
  (void)tank.SetHoldingRegister(1, 620);  // level in litres

  supermb::TcpServer server;
  (void)server.AddUnit(pump);
  (void)server.AddUnit(tank);
  server.SetAccept(&OnConnect);
  server.SetOnDisconnect(&OnDisconnect);
  server.SetOnRequest(&OnRequest);
  if (!server.Listen(show ? "127.0.0.1" : "0.0.0.0", port)) {
    (void)std::fprintf(stderr, "Cannot listen on port %u\n", static_cast<unsigned>(port));
    return 1;
  }
  g_server = &server;
  (void)std::signal(SIGINT, OnSignal);
  (void)std::signal(SIGTERM, OnSignal);
  (void)std::printf("Units 1 and 2 on port %u.%s\n", static_cast<unsigned>(server.Port()),
                    show ? "" : " Ctrl+C to stop.");
  (void)std::fflush(stdout);

  bool ok = true;
  std::thread client;
  if (show) {
    client = std::thread([&ok, &server] {
      ok = AskAsAClient(server.Port());
      g_stop = true;
      (void)server.Wake();  // the thread in Poll() has nothing else to wake it
    });
  }
  while (!g_stop) {
    (void)server.Poll(supermb::kWaitForever);  // returns when something was served, and when it is woken
    (void)std::fflush(stdout);
  }
  if (client.joinable()) {
    client.join();
  }
  server.Close();
  g_server = nullptr;

  const supermb::core::ServerCounters counters = server.Counters();
  (void)std::printf("%u requests, %u of them refused\n", static_cast<unsigned>(counters.requests),
                    static_cast<unsigned>(counters.exceptions));
  return ok ? 0 : 1;
}
