/**
 * @file example_tcp_server.cpp
 * @brief A Modbus TCP server for many clients at once, in a dozen lines: TcpServer does the sockets
 *
 *   ./example_tcp_server [port] [trace] [rtu|ascii]   (default port 5502; "trace" prints every frame; "rtu" and
 *                                                      "ascii" take RTU or ASCII frames over TCP, as serial
 *                                                      device servers pass them on)
 *
 * One thread, no sleeps: Poll() waits in the operating system for all clients at once, answers what comes in and
 * returns, and between two calls the program updates its own values. It waits without a time limit; Ctrl+C wakes
 * it. Try it with
 *
 *   mbpoll -m tcp -a 1 -0 -r 0 -c 10 -1 -p 5502 127.0.0.1
 *
 * The same server on the core alone, with its own poll() loop, is examples/core/example_core_tcp_server.cpp.
 * Several devices behind one port, and who is asking: example_tcp_units.cpp.
 */

#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "super_modbus/transports.hpp"

namespace {

volatile std::sig_atomic_t g_stop = 0;
supermb::TcpServer *g_server = nullptr;

void OnSignal(int /*signal*/) {
  g_stop = 1;
  if (g_server != nullptr) {
    (void)g_server->Wake();  // the server waits without a time limit: this ends the wait
  }
}

}  // namespace

int main(int argc, const char *argv[]) {
  const auto port = static_cast<uint16_t>(argc > 1 ? std::atoi(argv[1]) : 5502);
  bool trace = false;
  bool rtu = false;
  bool ascii = false;
  for (int i = 2; i < argc; ++i) {
    trace = trace || std::strcmp(argv[i], "trace") == 0;
    rtu = rtu || std::strcmp(argv[i], "rtu") == 0;
    ascii = ascii || std::strcmp(argv[i], "ascii") == 0;
  }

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
  if (rtu) {
    server.SetFraming(supermb::TcpFraming::kRtu);  // the one line it takes; unit 1 answers, as on a serial line
  } else if (ascii) {
    server.SetFraming(supermb::TcpFraming::kAscii);
  }
  const char *const speaks = ascii ? "ASCII over TCP" : "TCP";
  supermb::TracePrinter printer(stderr);
  if (trace) {
    server.SetTrace(&supermb::TracePrinter::Trace, &printer);
  }
  if (!server.Listen("0.0.0.0", port)) {
    (void)std::fprintf(stderr, "Cannot listen on port %u\n", static_cast<unsigned>(port));
    return 1;
  }
  g_server = &server;
  (void)std::signal(SIGINT, OnSignal);
  (void)std::signal(SIGTERM, OnSignal);
  (void)std::printf("Modbus %s server on port %u. Ctrl+C to stop.\n", rtu ? "RTU over TCP" : speaks,
                    static_cast<unsigned>(server.Port()));
  (void)std::fflush(stdout);

  uint32_t served = 0;
  while (g_stop == 0) {
    // Returns as soon as something was served, and when the signal handler wakes it. A program with work of its
    // own to do at intervals gives the interval instead: Poll(100).
    const int requests = server.Poll(supermb::kWaitForever);
    if (requests > 0) {
      served += static_cast<uint32_t>(requests);
    }
    // The application's own work, in the same thread as the requests: no locking needed
    (void)slave.SetInputRegister(0, static_cast<uint16_t>(served));
    (void)slave.SetInputRegister(1, static_cast<uint16_t>(server.Clients()));
  }

  g_server = nullptr;
  const supermb::core::ServerCounters counters = server.Counters();
  const supermb::TcpServerStats &stats = server.Stats();
  (void)std::printf("\n%u requests (%u exceptions, %u bad frames) from %u clients\n",
                    static_cast<unsigned>(counters.requests), static_cast<unsigned>(counters.exceptions),
                    static_cast<unsigned>(counters.bad_frames), static_cast<unsigned>(stats.accepted));
  return 0;
}
