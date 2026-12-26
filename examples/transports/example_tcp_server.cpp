/**
 * @file example_tcp_server.cpp
 * @brief A Modbus TCP server for many clients at once, in a dozen lines: TcpServer does the sockets
 *
 *   ./example_tcp_server [port] [trace]       (default port 5502; "trace" prints every frame)
 *
 * One thread, no sleeps: Poll() waits in the operating system for all clients at once, answers what comes in and
 * returns, and between two calls the program updates its own values. Try it with
 *
 *   mbpoll -m tcp -a 1 -0 -r 0 -c 10 -1 -p 5502 127.0.0.1
 *
 * The same server on the core alone, with its own poll() loop, is examples/core/example_core_tcp_server.cpp.
 */

#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "super_modbus/transports.hpp"

namespace {

volatile std::sig_atomic_t g_stop = 0;

void OnSignal(int /*signal*/) {
  g_stop = 1;
}

}  // namespace

int main(int argc, const char *argv[]) {
  const auto port = static_cast<uint16_t>(argc > 1 ? std::atoi(argv[1]) : 5502);
  const bool trace = argc > 2 && std::strcmp(argv[2], "trace") == 0;
  (void)std::signal(SIGINT, OnSignal);
  (void)std::signal(SIGTERM, OnSignal);

  // What the server publishes: holding registers and coils that clients may write, and values of its own
  supermb::TcpSlave slave(1);
  slave.AddHoldingRegisters({0, 1000});
  slave.AddInputRegisters({0, 10});
  slave.AddCoils({0, 16});
  slave.AddDiscreteInputs({0, 8});
  slave.SetAcceptAnyUnitId(true);  // there is one device behind this port, whatever unit id a client is set to

  supermb::TcpServer server(slave);
  server.SetMaxClients(64);          // one more, and the client that has been silent the longest makes room
  server.SetIdleTimeout(5 * 60000);  // clients that ask nothing for five minutes are disconnected
  supermb::TracePrinter printer(stderr);
  if (trace) {
    server.SetTrace(&supermb::TracePrinter::Trace, &printer);
  }
  if (!server.Listen("0.0.0.0", port)) {
    (void)std::fprintf(stderr, "Cannot listen on port %u\n", static_cast<unsigned>(port));
    return 1;
  }
  (void)std::printf("Modbus TCP server on port %u. Ctrl+C to stop.\n", static_cast<unsigned>(server.Port()));
  (void)std::fflush(stdout);

  uint32_t served = 0;
  while (g_stop == 0) {
    // Returns as soon as something was served, and after 100 ms at the latest so that Ctrl+C is noticed
    const int requests = server.Poll(100);
    if (requests > 0) {
      served += static_cast<uint32_t>(requests);
    }
    // The application's own work, in the same thread as the requests: no locking needed
    (void)slave.SetInputRegister(0, static_cast<uint16_t>(served));
    (void)slave.SetInputRegister(1, static_cast<uint16_t>(server.Clients()));
  }

  const supermb::core::ServerCounters counters = server.Counters();
  const supermb::TcpServerStats &stats = server.Stats();
  (void)std::printf("\n%u requests (%u exceptions, %u bad frames) from %u clients\n",
                    static_cast<unsigned>(counters.requests), static_cast<unsigned>(counters.exceptions),
                    static_cast<unsigned>(counters.bad_frames), static_cast<unsigned>(stats.accepted));
  return 0;
}
