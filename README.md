# Super Modbus

[![CI](https://github.com/eschumacher/super_modbus/actions/workflows/ci.yml/badge.svg)](https://github.com/eschumacher/super_modbus/actions/workflows/ci.yml)
[![codecov](https://codecov.io/gh/eschumacher/super_modbus/branch/main/graph/badge.svg)](https://codecov.io/gh/eschumacher/super_modbus)

A modern C++ Modbus library designed for easy integration into any project. The library provides a clean abstraction layer that separates the Modbus protocol logic from the underlying communication mechanism.

## Features

- **Portable core**: Header-only C++11 with no I/O, heap, exceptions or threads; usable on microcontrollers and in event loops
- **Transport Abstraction**: Works with any byte I/O mechanism (serial, TCP, memory, etc.) through a simple interface
- **Three layers, each usable alone**: the core, the masters and slaves, and the transports are a directory, a header and a library target each (see [Three layers](#three-layers-use-as-much-as-you-need))
- **Ready-made transports**: TCP, UDP and serial ports for Linux, macOS and Windows in an optional library of their own, so a desktop or server program needs no I/O code; the TCP and UDP ones and the TCP server also run on an ESP32 (ESP-IDF)
- **Firmware examples that run**: an RTU server on a bare Cortex-M3 in 7.2 kB of flash and 752 bytes of RAM, and an ESP-IDF project for the ESP32, both built and run in emulators by CI
- **Ready-made servers**: `TcpServer` serves many clients at once from one thread, with connection limits, idle timeouts and an access filter, in Modbus TCP, RTU over TCP or ASCII over TCP; `UdpServer` does the same on a UDP port
- **Several devices behind one address or on one line**: a server answers for any number of unit ids, each with data of its own, as a gateway, a data concentrator or a simulated plant has to
- **A server that knows who is asking**: every request can be seen with the client that sent it before it is carried out, and be refused, ignored or answered later without keeping other clients waiting
- **Made for links that fail**: a TCP transport that notices a dead peer and connects again by itself, RS-485 direction control on serial ports, and a trace of every frame with counters of what went wrong, on masters, slaves and the core alike
- **Modbus RTU Support**: Full RTU frame encoding/decoding with CRC-16 verification
- **Modbus TCP Support**: Full TCP frame encoding/decoding with MBAP header support
- **Modbus ASCII Support**: ASCII hex framing with LRC (same PDU as RTU)
- **Modbus UDP**: Same MBAP format as TCP; use `TcpMaster`/`TcpSlave` with `UdpTransport`, or `UdpServer`
- **RTU over TCP**: Use `RtuMaster`/`RtuSlave` with `TcpTransport`, or `TcpServer` with `SetFraming(TcpFraming::kRtu)`
- **ASCII over TCP**: `AsciiMaster`/`AsciiSlave` with `TcpTransport`, or `TcpServer` with `SetFraming(TcpFraming::kAscii)`
- **Master/Client Functionality**: Read and write registers from Modbus devices
- **Slave/Server Functionality**: Process Modbus requests and respond
- **C++17 for the blocking classes, C++11 for the core**: no dependencies beyond the standard library
- **Configurable wire format**: Byte order (big-endian by default, or little-endian) and word order for 32-bit values
- **32-bit float support**: Master `ReadFloats`/`WriteFloats` and slave `AddFloatRange`/`SetFloat` for two-register floats with configurable byte/word order
- **Enron (Daniel) Modbus**: registers of 32 bits at one address, integers and floats, for flow computers and their hosts; on every transport, in the core, the masters and the slaves
- **Tested from several sides**: over 500 unit tests run against RTU, ASCII and TCP alike and reach 98.9% of the core's branches; fuzz targets for everything that parses bytes, with their corpus replayed by the tests; the whole suite also runs on Windows and an emulated big-endian machine; interoperability checks against pymodbus and mbpoll in CI

## Three layers: use as much as you need

Everything that is Modbus lives in a portable core that performs no I/O. The blocking masters and slaves are a thin layer on top of it, and the transports and the TCP server a third layer on top of those. Each layer is a directory, a header to include and a library target of its own, so you take the core alone, the core with the masters and slaves, or all of it.

```text
┌───────────────────────────────────────────────────────────────────────────┐
│ 3. Transports (optional; Linux, macOS, BSD, Windows; sockets: ESP-IDF)    │
│    TcpTransport, UdpTransport, SerialTransport, TcpServer, UdpServer      │
├───────────────────────────────────────────────────────────────────────────┤
│ 2. Blocking masters and slaves (C++17)                                    │
│    RtuMaster/Slave, AsciiMaster/Slave, TcpMaster/Slave                    │
│    over any ByteTransport: one of the above, or your own                  │
├───────────────────────────────────────────────────────────────────────────┤
│ 1. Portable core (C++11, header-only, supermb::core)                      │
│    Client<Framing>, ServerSession<Framing>, your DataModel                │
│    RtuFraming, AsciiFraming, MbapFraming (TCP, UDP)                       │
└───────────────────────────────────────────────────────────────────────────┘
```

| | 1. Core | 2. Masters and slaves | 3. Transports |
|---|---|---|---|
| You get | All of Modbus as bytes in, bytes out: no I/O, heap, threads or clock | `master.ReadHoldingRegisters(...)` that waits for the answer; slaves with registers | Sockets, serial ports and a TCP server: complete programs |
| Use it when | Microcontrollers, RTOS tasks, event loops, async frameworks, older compilers, your own data storage | You have threads and a way to wait for bytes, but your own I/O (an RTOS, a vendor's driver, TLS, a radio) | You have Linux, macOS or Windows and want it to just work; or an ESP32, for TCP and UDP |
| Include | `super_modbus/core/core.hpp` | `super_modbus/super_modbus.hpp` | `super_modbus/transports.hpp` |
| CMake target | `super-modbus::core` | `super-modbus::super-modbus` | `super-modbus::transports` |
| pkg-config | `super-modbus-core` | `super-modbus` | `super-modbus-transports` |
| Headers | `include/super_modbus/core/` | `include/super_modbus/blocking/` | `include/super_modbus/transports/` |
| Sources | none: header-only | `src/blocking/` | `src/transports/` |
| Needs | C++11 | C++17 and layer 1 | an operating system and layers 1 and 2 |
| Examples | `examples/core/`, `examples/platforms/cortex-m/` | `examples/blocking/` | `examples/transports/`, `examples/platforms/esp32/` |

Each header and target brings the layers below it along, so one include and one target is all a program names. The core does not depend on anything outside its directory: to use it without CMake, or in a firmware project, copy `include/super_modbus/core/` and include `core.hpp`.

### Portable core

`#include "super_modbus/core/core.hpp"`. It needs a C++11 compiler and `<stdint.h>`, `<stddef.h>` and `<string.h>`: no heap, exceptions, RTTI, threads or clock. You pass in the bytes you received, however they were split, and the current time; it tells you what to send.

A server, with your application's data behind it:

```cpp
#include "super_modbus/core/core.hpp"
using namespace supermb;
using namespace supermb::core;

class MyData final : public DataModel {
 public:
  ExceptionCode ReadHoldingRegisters(uint16_t address, MutableRegisterView out) override {
    for (uint16_t i = 0; i < out.size(); ++i) {
      out.Set(i, read_sensor(address + i));
    }
    return ExceptionCode::kNone;
  }
  // Handlers you do not override answer "illegal function"
};

MyData data;
ServerSession<RtuFraming> server(data, 1);  // or AsciiFraming, MbapFraming

void on_receive(const uint8_t *bytes, size_t size) {
  uint8_t reply[RtuFraming::kMaxAduSize];
  ByteView in(bytes, size);
  while (size_t n = server.Process(in, reply)) {
    uart_send(reply, n);
  }
}
```

On serial lines, also call `server.NotifyIdle(reply)` when nothing has arrived for a few milliseconds, so that a corrupted request cannot hold back the next one.

One session can answer for several devices, each under its own unit id and with its own data:

```cpp
UnitTable<3> units;                          // room for three; no heap
units.Add(1, pump);                          // a DataModel each
units.Add(2, tank);
ServerSession<RtuFraming> server(units);     // instead of (data, 1)
```

A request goes to the unit its frame names, and a serial broadcast to all of them. Implement `UnitMap` yourself to look units up some other way. Over TCP, where clients also write 0 or 255 for "the device at this address", those reach the unit if there is exactly one; with several, each answers to its own id only.

To see every request before it is carried out, give the session a function. It is told the unit, the function code and the PDU, and decides what happens:

```cpp
RequestDecision OnRequest(void *context, const RequestInfo &request) {
  if (!request.known) {                                        // no unit here has that id
    return RequestDecision::Refuse(ExceptionCode::kGatewayPathUnavailable);
  }
  if (request.function_code == 0x06 && !writes_allowed) {
    return RequestDecision::Refuse(ExceptionCode::kIllegalFunction);
  }
  return RequestDecision::Execute();                           // or Ignore(), or Later()
}
server.SetOnRequest(&OnRequest, context);
```

`Later()` sends nothing now: keep `request.Id()`, and when the answer is there, `server.EncodeReply(id, response_pdu, frame)` or `server.EncodeException(id, code, frame)` gives you the frame to send. Requests that arrive meanwhile are served as usual. That is what a gateway needs, which has to ask a device before it can answer. A session without a function serves as before, at the price of one comparison for each request.

A client never waits either. You start requests, hand over what arrives and the time, and hear how each request ended, through a callback or by polling:

```cpp
Client<MbapFraming> client;                      // RtuFraming, AsciiFraming: the same code
uint8_t frame[MbapFraming::kMaxAduSize];

void OnRegisters(void *context, const Reply &reply) {
  if (reply.status == Status::kOk) {
    use(reply.Registers());                      // valid until this function returns
  }                                              // otherwise: kException (reply.exception), kTimeout, ...
}

// Start a request: nothing is sent or awaited here, you get the bytes to send
Started started = client.Start(Request::ReadHoldingRegisters(1, 0, 10), frame, now_ms, &OnRegisters, context);
if (started.size != 0) {
  send(frame, started.size);
}

// Whenever bytes arrive, and whenever the timer below fires
client.Process(ByteView(bytes, count), now_ms);  // calls OnRegisters when the request has ended

// How long to wait if nothing arrives: until the earliest request times out
uint32_t wait_ms;
if (client.NextTimeout(now_ms, wait_ms)) {
  arm_timer(wait_ms);
}
```

- A response is reported with the byte that completes it. Nothing in the library sleeps, polls a clock or waits for a silent line, so it adds no latency of its own: `bench/bench_latency` measures the event-driven client within a few microseconds of a plain socket echo.
- Over TCP and UDP several requests can be outstanding at once (eight by default, `Client<MbapFraming, N>` for another number), and responses are matched by transaction id in whatever order they arrive. On a serial line, where the protocol allows one request at a time, `Start()` answers `Status::kBusy` until the previous request has been reported.
- Without a callback, call `client.Poll(in, now_ms, reply)` until it returns false: it hands out the same replies one at a time.
- Every request that was started is reported exactly once: with its response, an exception, a timeout, or the status given to `Abort()` when the connection is lost.
- The response is checked against the request before it is reported as `kOk` (quantity, byte counts, the echo of a write), and `Reply` gives typed access to it: `Registers()`, `WideRegisters()`, `Bits()`, `Data()`, `ExceptionStatus()`, `EventCounter()`.

`examples/core/example_core.cpp` is a complete program, and `examples/core/example_event_loop.cpp` runs a client with pipelined requests and timeouts in a single-threaded `poll()` loop.

## Quick Start

### Master (client)

`RtuMaster`, `AsciiMaster` and `TcpMaster` offer the same calls; only the framing differs.

```cpp
#include "super_modbus/transports.hpp"   // everything; super_modbus/super_modbus.hpp with a transport of your own

auto transport = supermb::TcpTransport::Connect("192.168.1.20", 502);   // or SerialTransport, UdpTransport, your own
supermb::TcpMaster master(transport);

// How long to wait for an answer, and how often to ask again when none (or a damaged one) arrives
master.SetTimeout(500);  // ms; the default is 1000
master.SetRetries(2);    // the default is 0. Device exceptions are answers and are never retried.

// Every call returns a Result: the value, or the reason there is none
auto registers = master.ReadHoldingRegisters(1, 0, 10);   // unit 1, address 0, 10 registers
if (registers) {
    for (uint16_t value : *registers) {
        // Registers are uint16_t, as on the wire. Cast to int16_t where the device defines one as signed.
    }
} else if (registers.status() == supermb::core::Status::kException) {
    supermb::ExceptionCode code = registers.exception();   // the device refused: illegal address, busy, ...
} else {
    supermb::core::Status why = registers.status();        // kTimeout, kTransportError, kMalformedResponse, ...
}

// Writes return a Result too
if (!master.WriteSingleRegister(1, 0, 42)) {
    // not written
}
std::vector<uint16_t> values = {100, 200, 300};
auto written = master.WriteMultipleRegisters(1, 0, values);

auto coils = master.ReadCoils(1, 0, 8);                    // Result<std::vector<bool>>

// What the device says it is (function code 43/14)
if (auto id = master.ReadDeviceIdentification(1)) {
    std::string vendor = id->Get(supermb::core::device_id::kVendorName);
}

// Anything the typed calls do not offer, such as a vendor's function code: send the PDU, get the response PDU
const uint8_t pdu[] = {0x41, 0x01, 0x02};
auto response = master.Execute(supermb::core::Request::Pdu(1, pdu));
```

A call waits in the transport for at most the timeout and returns as soon as the response is there; nothing sleeps. `examples/transports/example_master.cpp` is a complete program.

### Slave (server)

```cpp
#include "super_modbus/super_modbus.hpp"

supermb::TcpSlave slave(1);           // unit id 1

// What it serves
slave.AddHoldingRegisters({0, 100});  // addresses 0-99
slave.AddInputRegisters({0, 50});
slave.AddCoils({0, 16});
slave.SetInputRegister(0, 215);       // your application updates the values
slave.SetDeviceIdentification(supermb::core::device_id::kVendorName, "Acme");   // optional: what it says it is

// Serve requests. In a thread of its own, wait in the transport: no sleep needed
while (running) {
    slave.Poll(transport, 100);       // serves a request the moment it arrives, or returns after 100 ms
}

// Or from a loop that has other work to do: returns at once if no request is waiting
slave.Poll(transport);
```

Unit ids over TCP: a TCP slave answers its own unit id and also 0 and 255, which TCP clients use to mean "the device at this address". Call `slave.SetAcceptAnyUnitId(true)` to answer every unit id. (On a serial line, unit 0 is a broadcast: the request is executed and never answered.)

If requests reach you some other way than through a `ByteTransport`, `slave.ProcessPdu(request_pdu)` executes a request PDU and returns the response PDU. To serve your application's own data rather than the slave's register storage, or to stay out of blocking calls altogether, use `core::ServerSession` with your own `core::DataModel` ([portable core](#portable-core)).

Threads: masters and slaves are not synchronized by themselves, and objects of their own in different threads share nothing. Use a master from one thread at a time. If one thread serves a slave while others update its values, give the slave a mutex and hold it around your own access:

```cpp
std::mutex mutex;
slave.SetMutex(mutex);                        // before serving starts; anything with lock() and unlock()

// The serving thread. The slave locks the mutex only while it executes a request, not while it waits for one
while (running) slave.Poll(transport, 100);   // or a TcpServer's Poll()

// Any other thread
{
    std::lock_guard<std::mutex> lock(mutex);
    slave.SetInputRegister(0, temperature);   // several calls under one lock are one change, as clients see it
    slave.SetInputRegister(1, humidity);
}
```

Do not lock a mutex around `Poll()` instead: the thread in `Poll()` would hold it nearly all the time, and the others would hardly ever get it.

To include everything at once: `#include "super_modbus/super_modbus.hpp"`.

### Transports for TCP, UDP and serial ports

`super-modbus-transports` is a separate small library with `ByteTransport` implementations for Linux, macOS and Windows. Nothing else depends on it: the core and the blocking classes build without it (`-DSUPER_MODBUS_TRANSPORTS=OFF`, and automatically on other systems).

```cpp
#include "super_modbus/transports.hpp"

// Client side
auto tcp = supermb::TcpTransport::Connect("plc.example", 502, 3000);   // name or address, port, connect timeout in ms
supermb::SerialTransport serial("/dev/ttyUSB0", 19200);                // 8E1 by default; "COM3" on Windows
supermb::SerialTransport other("/dev/ttyUSB1", 9600, 'N', 8, 2);       // parity, data bits, stop bits
auto udp = supermb::UdpTransport::Connect("192.168.1.20", 502);        // use it with TcpMaster
if (!tcp.IsOpen()) { /* could not connect */ }

// Server side
supermb::TcpListener listener("0.0.0.0", 502);
supermb::TcpSlave slave(1);
while (running) {
    supermb::TcpTransport client = listener.Accept(100);   // waits up to 100 ms; not open if nobody came
    while (running && client.IsOpen()) {                   // closed when the client leaves
        slave.Poll(client, 100);
    }
}
```

All of them wait for bytes in the operating system (`poll`, `select`, serial port timeouts), so nothing sleeps and a reply is seen the moment it arrives. Sockets have `TCP_NODELAY` set and never raise `SIGPIPE`. `Handle()` gives you the socket for your own event loop. They are tested against the real operating system on Linux and Windows in CI, with one exception: CI has no serial ports on Windows, so `SerialTransport` is only compiled there, not run. On macOS they use the same code as on Linux, apart from a few lines; CI does not build or run them there (see [Versions and stability](#versions-and-stability)).

The loop above serves one client at a time. For many at once, use `TcpServer`:

#### A TCP server for many clients

```cpp
supermb::TcpSlave slave(1);
slave.AddHoldingRegisters({0, 100});

supermb::TcpServer server(slave);                 // or TcpServer(model, unit_id) with a core::DataModel of your own
if (!server.Listen("0.0.0.0", 502)) { /* the port is taken, or needs privileges */ }
while (running) {
    server.Poll(100);                             // serves what arrives, at once; returns after 100 ms at the latest
    slave.SetInputRegister(0, ReadSensor());      // your own work, in the same thread: no locking
}
```

Everything happens inside `Poll()`, in your thread: it waits in the operating system for all clients at once and answers a request the moment it arrives, so there are no threads, locks or sleeps. With a timeout of 0 it never waits, for a loop that has other work.

- **Clients that misbehave**: one that sends something other than Modbus TCP is disconnected. One that stops reading its replies holds up nobody else, and is disconnected after `SetWriteTimeout()` (5 s).
- **Clients that vanish**: keepalive is on (`SetKeepAlive()`), so the connections of clients that lost power are found and freed. `SetIdleTimeout()` disconnects clients that have asked nothing for a time of your choosing.
- **Too many clients**: at `SetMaxClients()` (32 unless set), a new client takes the place of the one that has been silent the longest, as the Modbus TCP implementation guide recommends, so that stale connections cannot lock everybody out.
- **Who may connect**: `SetAccept(function)` is asked about every client, with its address.
- **What happened**: `SetTrace()` and `Counters()` as for a slave, over all clients together, and `Stats()` for the connections: accepted, refused, closed, and why.

`examples/transports/example_tcp_server.cpp` is a complete program. The same server built on the core alone, with its own `poll()` loop, is `examples/core/example_core_tcp_server.cpp`; start from that one if you have your own event loop.

**Several devices behind one address.** Give the server its units one by one, each a slave or a `core::DataModel` of your own:

```cpp
supermb::TcpServer server;
server.AddUnit(pump);                 // a TcpSlave: under its own unit id
server.AddUnit(2, tank_model);        // or a core::DataModel and the id it answers to
```

Each unit answers to its own id. A request for an id that no unit has is not answered, as on a serial line, unless the request function below decides otherwise. Units can be added and removed while clients are connected.

**Who is asking.** Every client has a number that counts up from 1, and its address and port (`TcpClient`). `SetAccept()` and `SetOnDisconnect()` tell you who comes and who goes, and why. Inside a trace function and inside your data model, `server.CurrentClient()` says whose request is being served. `Disconnect(id)` ends a client's connection.

**Deciding about a request.** `SetOnRequest(function)` is asked about every request before a unit sees it, with the client that sent it:

```cpp
supermb::core::RequestDecision OnRequest(void *context, const supermb::TcpRequest &request) {
    using supermb::core::RequestDecision;
    Log(request.client.address, request.unit_id, request.function_code);
    if (request.function_code == 0x06 && !MayWrite(request.client.address)) {
        return RequestDecision::Refuse(supermb::ExceptionCode::kIllegalFunction);
    }
    return RequestDecision::Execute();        // or Ignore(), or Later()
}
server.SetOnRequest(&OnRequest, context);
```

**Answering later.** With `Later()` nothing is sent now, and every other request is served meanwhile, those of the same client included. When the answer is there, `server.Reply(id, response_pdu)` or `server.ReplyException(id, code)` sends it under the transaction id of its request; `id` is what `request.Id()` gave. The server keeps no list of what it put off, and tells you with `false` that the client has left in the meantime.

**Waking the server.** `Poll(supermb::kWaitForever)` waits until there is something to serve. `server.Wake()` ends that wait, from any thread and, on POSIX systems, from a signal handler: that is how a server without a time limit is stopped, and how a thread that has the answer to a request that was put off hands it over. Everything else of the server belongs to the thread that calls `Poll()`. For this, a server that listens holds one UDP socket on the loopback address, which `Close()` gives back.

```cpp
// The thread that serves                         // Any other thread
while (running) {                                 queue.Push(id, answer);
    server.Poll(supermb::kWaitForever);           server.Wake();
    while (queue.Pop(id, answer)) {
        server.Reply(id, answer);
    }
}
```

`examples/transports/example_tcp_units.cpp` shows units, clients and the request function at work.

**RTU over TCP.** Serial device servers and some gateways pass RTU frames through a TCP connection unchanged. One line makes the server speak that instead of Modbus TCP, with everything above as it is:

```cpp
server.SetFraming(supermb::TcpFraming::kRtu);     // before Listen()
```

A unit id is then an address on a line: each unit answers to its own id only, a request for unit 0 is a broadcast that every unit carries out and nobody answers, and `transaction_id` is 0. Frames are found by their function code and CRC, so the server needs no silence between them, and bytes that are no frame are skipped and counted as `bad_frames` and not a reason to disconnect.

`TcpFraming::kAscii` does the same for Modbus ASCII: frames of hexadecimal text that begin with a colon and end with CR LF, with unit ids as above. Whatever lies between two frames is skipped.

One more function exists for tools that test clients: `SetOnSend(function)` is shown every frame just before it goes out and may change it or keep it back, to stand in for a device that answers wrongly. A server that is meant to behave has no use for it.

#### A UDP server

Modbus over UDP uses the frames of Modbus TCP, one in each datagram. `UdpServer` answers every datagram where it came from, for one unit or for many, and waits and wakes as `TcpServer` does:

```cpp
supermb::UdpServer server(slave);                 // or UdpServer(model, unit_id), or UdpServer() and AddUnit()
if (!server.Bind("0.0.0.0", 502)) { /* the port is taken, or needs privileges */ }
while (running) {
    server.Poll(supermb::kWaitForever);           // returns as soon as something was answered, or on Wake()
}
```

There are no connections, so nobody is accepted, limited or timed out: `CurrentClient()` gives the address and port of whoever sent the datagram that is being answered, to a trace function and to your data model. A datagram that does not hold exactly one frame is not answered. UDP may lose a datagram in either direction, and a master that hears nothing asks again, so a write can be carried out twice: that is the protocol's, not the server's. The request function, the replies that are given later and the send function work as they do for `TcpServer`: `SetOnRequest()`, `Reply()` and `ReplyException()`, `SetOnSend()`. A request that is put off is remembered by the address it came from (`UdpRequest::Id()`), and its reply is sent there. `examples/transports/example_udp_server.cpp` is a complete program.

#### Staying connected over TCP

A master that runs for months meets devices that restart and cables that are pulled. Two settings on `TcpTransport` deal with that:

```cpp
auto tcp = supermb::TcpTransport::Connect("plc.example", 502, 3000);
tcp.SetKeepAlive(10, 5, 3);       // probe a silent peer after 10 s, every 5 s, and give up after 3 probes
tcp.SetAutoReconnect(true, 1000); // connect again when the connection is lost; after a failure, not before 1000 ms
supermb::TcpMaster master(tcp);   // also if the device is not there yet: requests fail until it is
```

- **`SetAutoReconnect`**: the request during which the connection is lost reports `kTransportError`; the next one connects again first, inside its `Write()`, for at most the connect timeout. After an attempt that fails, requests fail at once until the retry interval is over, so a loop that polls quickly neither stalls nor floods a device that is starting up. Nothing sleeps or runs in the background. `Reconnect()` does the same when you ask for it, and `Connects()` counts the connections made.
- **`SetKeepAlive`**: without it a peer that vanishes without closing the connection (power loss, a pulled cable) is not noticed for many minutes: every request simply times out, and the transport never reconnects. With it the operating system probes an idle connection and gives it up when the probes go unanswered. On Linux the same limit applies to requests that are never acknowledged, which was measured here: with the packets to a device dropped, a master with `SetKeepAlive(2, 1, 2)` was told the connection was lost after 4.4 s, and one without it was still collecting timeouts after 12 s. macOS and Windows are given the same settings but apply their own limit to unacknowledged data; if that is too slow for you there, call `Reconnect()` after a few `kTimeout` results in a row.

Both also work on the connections a `TcpListener` accepts, where keepalive frees the connections of clients that have gone.

#### RS-485

On an RS-485 line somebody has to switch the transceiver to sending for each frame and back. USB adapters do that themselves and need nothing. Where the port's RTS line is wired to the transceiver, as on many embedded boards, tell the transport:

```cpp
supermb::SerialTransport port("/dev/ttyS1", 19200);
supermb::Rs485Settings rs485;
rs485.mode = supermb::Rs485Mode::kDriver;   // the serial driver switches: exact, where the port supports it
// rs485.mode = supermb::Rs485Mode::kRts;   // or: the transport sets RTS around each write, on any port with RTS
// rs485.rts_high_to_send = false;          // for hardware that is wired the other way round
// rs485.delay_before_send_ms = 1;          // time for the transmitter to turn on, and to stay on at the end
if (!port.SetRs485(rs485)) { /* this port cannot do that */ }
```

`kDriver` uses the kernel's RS-485 mode on Linux and the driver's RTS toggle on Windows; the driver knows when the last bit has left and switches back exactly then. `kRts` works wherever there is an RTS line, macOS included, but can only be as exact as the system's report that everything was sent: if the first bytes of fast devices' replies go missing, switch to `kDriver` or a self-switching adapter. `SetRs485()` returns false, and changes nothing, if the port cannot do what is asked.

This has been checked as far as it can be without the hardware: the order of events against a recorded line in the tests, and the system calls a Linux port receives. It has not yet driven a real transceiver.

### Seeing what happens on the line

When a device does not answer the way it should, the first questions are what was sent, what came back, and how often it goes wrong. Masters, slaves and the core's `Client` and `ServerSession` all answer them the same way:

```cpp
supermb::TracePrinter printer(stderr);                       // TracePrinter::Format::kText for Modbus ASCII
master.SetTrace(&supermb::TracePrinter::Trace, &printer);    // slave.SetTrace(...) likewise
//      0.000 TX 01 03 00 00 00 02 C4 0B
//      0.004 RX 01 03 04 00 0A 00 0B 5A 3C

const supermb::core::ClientCounters counters = master.Counters();
// requests, ok, exceptions, timeouts, malformed, framing_errors, aborted, unexpected_frames, bad_frames
```

`TracePrinter` belongs to the masters and slaves (`super_modbus/blocking/trace_printer.hpp`). `SetTrace()` takes any function `void(void *context, const core::TraceEvent &)`, so the bytes can go to your own log instead; it is a plain function pointer with a context, like the rest of the core, and needs no heap. A trace that is not set costs one comparison per frame, a counter one addition. A slave's `Counters()` are `requests`, `replies`, `exceptions`, `broadcasts`, `ignored` (frames for other units) and `bad_frames`; a `ServerSession` and a `TcpServer` also count `deferred`, the requests their request function put off.

`bad_frames` counts the times received bytes had to be dropped because no valid frame began with them: failed checksums, noise, frames cut short. On a master it is the number to watch for a bad cable or missing termination. On a slave that shares its line with other slaves it also counts their responses, which a slave cannot tell from noise.

### Implementing Custom Transport

For anything else (an RTOS, a vendor's UART driver, TLS, a radio, a test double), implement the `ByteTransport` interface. A transport is two functions (three if it buffers what it writes):

```cpp
#include "super_modbus/super_modbus.hpp"   // or just super_modbus/blocking/byte_transport.hpp

class MySerialTransport : public supermb::ByteTransport {
public:
    // Return what has arrived, waiting up to timeout_ms for the first byte.
    // 0 = nothing arrived in time, negative = failed or closed by the other side.
    int Read(supermb::core::ByteSpan buffer, uint32_t timeout_ms) override {
        if (!your_serial_wait_readable(timeout_ms)) {   // poll(), select(), a semaphore given by the receive interrupt, ...
            return 0;
        }
        return your_serial_read(buffer.data(), buffer.size());
    }

    int Write(supermb::core::ByteView data) override {
        return your_serial_write(data.data(), data.size());
    }

    bool Flush() override {   // optional
        return your_serial_flush();
    }
};
```

**Where the blocking classes wait.** They have no sleep and no polling loop of their own: whenever they need bytes, they call `Read()` with the time that is left, and the transport waits in the operating system. A reply is therefore processed the moment it arrives. `timeout_ms` is `0` for "do not wait" and `supermb::kWaitForever` for "no limit". `src/transports/os_socket.cpp` shows the wait for a POSIX file descriptor and for a Windows socket.

- A master waits for at most its timeout (`SetTimeout()`, default 1000 ms).
- `slave.Poll(transport)` returns at once if no request is waiting, for loops that have other work to do. `slave.Poll(transport, wait_ms)` waits up to `wait_ms` for a request, so a thread that only serves requests needs no sleep: `while (running) slave.Poll(transport, 100);`
- If your platform has nothing to wait on, derive from `supermb::PollingTransport` and implement `ReadAvailable()` (return what has arrived, without waiting). It then waits by asking again every millisecond, which costs up to a millisecond per exchange; it is the only place in the library that sleeps.
- If you do not want any call to block, use the event-driven `core::Client` and `core::ServerSession` of the [portable core](#portable-core), which never wait at all.

The library reads a frame in several small pieces. If your medium delivers whole messages (UDP, radio, USB), keep the part of a message that did not fit in `buffer` for the next `Read()`; see `src/transports/udp_transport.cpp`.

The `MemoryTransport` class is provided for testing purposes only.

### Wire format and 32-bit values

Modbus registers have 16 bits, and the specification does not say how a value of 32 bits is sent. Devices do it in one of two ways. Find out which from the device's register list: if the floats are at 100, 102, 104, each takes two registers; if they are at 7001, 7002, 7003, each has one address of its own.

| | Two registers per value | Wide registers (Enron, Daniel) |
|---|---|---|
| Two floats from address A are at | A and A+2 | A and A+1 |
| Quantity in the request | 4 | 2 |
| Bytes in the response | 8 | 8 |
| Master | `ReadFloats`, `WriteFloats` | `ReadWideFloats`, `WriteSingleWideFloat`, `WriteMultipleWideFloats`; `ReadWideHoldingRegisters`, `ReadWideInputRegisters`, `WriteSingleWideRegister`, `WriteMultipleWideRegisters` |
| Slave | `AddFloatRange`, `SetFloat` | `AddWideHoldingRegisters`, `AddWideInputRegisters`, `SetWideHoldingFloat`, `SetWideHoldingRegister`, ... |

**Byte and word order** are set with `WireFormatOptions` when you construct a master or slave: `RtuMaster(transport, options)`, `TcpSlave(unit_id, options)`.

- **Byte order**: `ByteOrder::BigEndian` (default, standard Modbus) or `ByteOrder::LittleEndian`, for every register.
- **Word order**: `WordOrder::HighWordFirst` (default) or `WordOrder::LowWordFirst`, for values of 32 bits, whichever way they are sent.

**Two registers per value.** `ReadFloats(unit_id, start_address, count)` and `WriteFloats(unit_id, start_address, values)`. The count is in floats; `FloatCountSemantics` in the options makes it a register count. On a slave, `AddFloatRange(start_register, register_count)` reserves registers for floats (an even number), and `SetFloat(float_index, value)` sets one. Writes of single registers in that range are refused.

**Wide registers.** The convention comes from Enron's and Daniel's flow computers, where 3001 to 3999 are registers of 16 bits, 5001 to 5999 integers of 32 bits and 7001 to 7999 floats. In the library any address can be wide, next to others that are not:

```cpp
supermb::TcpSlave slave(1);
slave.AddHoldingRegisters({3001, 100});
slave.AddWideHoldingRegisters({5001, 100});
slave.AddWideHoldingRegisters({7001, 100});
slave.SetWideHoldingFloat(7001, 101.325F);

auto pressures = master.ReadWideFloats(1, 7001, 4);        // four floats: quantity 4, 16 bytes
master.WriteSingleWideRegister(1, 5001, 1234567);          // function code 6, with four bytes of data
```

- The address on the wire is the register number: 7001 is sent as 7001, with nothing subtracted.
- A request holds at most 62 values to read and 61 to write.
- A write with function code 6 carries four bytes of data, and so does its response. An RTU frame does not say how long it is, so both sides have to know which addresses are wide: a slave does from what you added, and a master from the call you make.
- In the core: `Request::ReadWideHoldingRegisters()` and its companions with `Reply::WideRegisters()`, and `IsWideHoldingRegister()`, `ReadWideHoldingRegisters()`, `WriteWideHoldingRegisters()` and the same for input registers in your `DataModel`. If you use `RtuFraming::Decoder` on its own, tell it with `SetWideWrites()`.
- Not supported: reading event logs and hourly or daily archives, for which these devices use registers 32, 701 and 702 and put a record number where the quantity goes. `Request::Pdu()` can send such a request.

Function codes 3 and 6 are tested against published example frames. Function code 16 follows from them (the quantity counts values, with four bytes for each), because no source we could read prints an example. Nothing here has been tried against a real flow computer.

`examples/blocking/example_enron.cpp` is a complete program.

## Implementation Status

### Fully Implemented Function Codes

All standard Modbus function codes are implemented in both RTU and TCP variants for both master and slave:

- **FC 1**: Read Coils
- **FC 2**: Read Discrete Inputs
- **FC 3**: Read Holding Registers
- **FC 4**: Read Input Registers
- **FC 5**: Write Single Coil
- **FC 6**: Write Single Register
- **FC 7**: Read Exception Status
- **FC 8**: Diagnostics
- **FC 11**: Get Com Event Counter
- **FC 12**: Get Com Event Log
- **FC 15**: Write Multiple Coils
- **FC 16**: Write Multiple Registers
- **FC 17**: Report Slave ID
- **FC 20**: Read File Record
- **FC 21**: Write File Record
- **FC 22**: Mask Write Register
- **FC 23**: Read/Write Multiple Registers
- **FC 24**: Read FIFO Queue
- **FC 43 / MEI 14**: Read Device Identification (basic, regular and extended objects, stream and individual access)

All function codes are fully tested with comprehensive test coverage for RTU, TCP, and ASCII implementations.

## Building

### Prerequisites

- CMake 3.15 or higher
- C++17 compatible compiler (CI builds with GCC 9 and later, Clang 14 and later, Apple Clang and MSVC 2022); C++11 is enough for the portable core
- Make or Ninja

### Quick Build

```bash
# Using build script (recommended)
./scripts/build.sh

# Or manually
mkdir -p build && cd build
cmake .. -DCMAKE_BUILD_TYPE=Release -DBUILD_EXAMPLES=ON
make -j$(nproc)
```

### Build Options

```bash
# Debug build with tests (tests build in every build type)
cmake .. -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTS=ON

# Release build without examples
cmake .. -DCMAKE_BUILD_TYPE=Release -DBUILD_EXAMPLES=OFF

# Without the TCP, UDP and serial transports (they are also left out on systems other than Linux, macOS, Windows)
cmake .. -DSUPER_MODBUS_TRANSPORTS=OFF

# For Windows from Linux, with MinGW-w64
cmake .. -DCMAKE_TOOLCHAIN_FILE=../cmake/toolchains/mingw-w64-x86_64.cmake -DBUILD_TESTS=OFF

# Build specific targets
cd build
make super-modbus              # Just the masters and slaves
make super-modbus-transports   # ... and the TCP, UDP and serial transports and the TCP and UDP servers
make example_master            # Master example
make example_slave             # Slave example
make example_loopback         # Loopback example
make super_modbus_tests      # Test suite (the program is test/run_tests)
```

### Installation

```bash
cd build
cmake .. -DCMAKE_INSTALL_PREFIX=/usr/local
make
sudo make install
```

Headers are installed to `include/super_modbus/`, the library to `lib/`.

### Using it from your CMake project

```cmake
find_package(super-modbus REQUIRED)        # installed, or:
add_subdirectory(third_party/super_modbus) # vendored (tests and examples are then off by default)

# One of these; each brings the layers below it along
target_link_libraries(app PRIVATE super-modbus::transports)    # everything: + TCP, UDP, serial ports, the servers
target_link_libraries(app PRIVATE super-modbus::super-modbus)  # masters and slaves over your own transport, C++17
target_link_libraries(app PRIVATE super-modbus::core)          # portable core only, header-only C++11
```

Without CMake:

```bash
c++ -std=c++17 app.cpp $(pkg-config --cflags --libs super-modbus-transports)   # or super-modbus, super-modbus-core
```

With a package manager (both give the same three targets; [`packaging/README.md`](packaging/README.md) has the details):

```bash
conan create .                                                         # in a checkout; then require super-modbus/0.4.0
vcpkg install super-modbus --overlay-ports=<checkout>/packaging/vcpkg
```

The core needs nothing but `include/` on the include path, or a copy of `include/super_modbus/core/`.

Static libraries are built unless you ask for shared ones (`-DBUILD_SHARED_LIBS=ON`), which carry the version: `libsuper-modbus.so.0.4` until 1.0, since a new minor version may change the ABI until then.

### Running Tests

```bash
cd build
ctest --output-on-failure --verbose
```

### Building Examples

```bash
cd build
cmake .. -DBUILD_EXAMPLES=ON
make

# Run examples
./example_core                            # portable core: client and server through two buffers
./example_bare_metal                      # portable core: RTU server as firmware would write it (simulated on a PC)
./example_event_loop                      # portable core: TCP client in a poll() loop, pipelined requests, no sleeps
./example_gateway                         # TCP to RTU gateway in one thread (here: on a simulated serial line)
./example_gateway /dev/ttyUSB0 19200 1502 # ... and on a real one
./example_loopback                        # blocking master and slave in one process
./example_slave 5502                      # TCP slave ("thermostat")
./example_tcp_server 5502                 # TCP server for many clients (TcpServer)
./example_tcp_server 5502 rtu             # ... taking RTU frames over TCP
./example_tcp_server 5502 ascii           # ... taking ASCII frames over TCP
./example_udp_server 5502                 # UDP server (UdpServer)
./example_tcp_units 5502                  # several units behind one port, and who is asking
./example_core_tcp_server 5502            # the same on the core alone, with its own poll() loop
./example_master tcp 127.0.0.1 5502       # master over TCP ...
./example_master rtu /dev/ttyUSB0 9600 1  # ... or over a serial port
./testable_slave /dev/ttyUSB0 9600 1      # RTU slave for Modbus Poll, mbpoll, ...
./testable_tcp_slave 127.0.0.1 5502 1     # TCP slave (test with mbpoll -m tcp ...)
```

[`examples/README.md`](examples/README.md) says which example to start from for your kind of project, and how to write a transport of your own. The blocking examples build wherever the transports do (Linux, macOS, Windows); `example_event_loop` and `example_core_tcp_server` run their own `poll()` loop and are built on Linux only. The examples are sorted by layer (`examples/core/`, `examples/blocking/`, `examples/transports/`); `tools/` holds the programs that the test scripts run against other Modbus software.

`examples/platforms/` holds complete firmware projects, each with its own build and README: [`cortex-m`](examples/platforms/cortex-m/) is an RTU server on a Cortex-M3 without an operating system (7.2 kB of flash, 752 bytes of RAM, on the core alone), and [`esp32`](examples/platforms/esp32/) is an ESP-IDF project with a Modbus TCP server over Wi-Fi and an RTU server on the USB port. CI runs both in emulators.

## Testing

### Unit Tests

The test suite has over 500 tests and runs in a few seconds:

- `test/core/`: the portable core (framing, client, server), including bytes arriving one at a time, noise, and resynchronisation. These tests reach 98.9% of the core's branches; what is left are checks that no caller can fail. CI fails below 97%.
- `test/blocking/test_master.cpp` and `test_slave.cpp`: every master function and every request a slave can receive, written once and run against RTU, ASCII and TCP. The requests and responses are the examples from the Modbus specification.
- `test/blocking/test_facade_io.cpp`: masters and slaves talking to each other over a simulated cable
- `test/transports/test_os_transports.cpp`: the TCP, UDP and serial transports against real sockets and pseudo-terminals
- `test/transports/test_tcp_server.cpp`: `TcpServer` with many clients at once, with clients that misbehave, with several units, with requests that are refused, answered later or woken for, and with RTU frames
- `test/transports/test_udp_server.cpp`: `UdpServer` with one unit and several, several clients, datagrams that are not one frame, and requests that are refused, answered later or changed on their way out
- `test/transports/test_threads.cpp`: what this file says about threads, with real threads; under ThreadSanitizer (a CI job) any access the rules do not cover fails the test
- `FuzzCorpus.*`: the fuzz targets, run over the inputs in `fuzz/corpus` (see [Fuzzing](#fuzzing))

CI runs the suite with GCC and Clang, with the address, undefined-behaviour and thread sanitizers and Valgrind, on Windows, and on s390x under QEMU. The last is a big-endian machine: registers are big-endian on the wire, so a byte-order mistake can go unnoticed on the little-endian machines everything else runs on. To do the same locally:

```bash
sudo apt-get install g++-s390x-linux-gnu qemu-user
cmake -S . -B build-s390x -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/s390x-linux-gnu.cmake -DBUILD_TESTS=ON
cmake --build build-s390x -j$(nproc) && ctest --test-dir build-s390x
```

Run tests with:

```bash
cd build
ctest --output-on-failure
```

### Fuzzing

`fuzz/` has libFuzzer targets for everything that parses bytes from the wire: the server side of the core (`fuzz_server`), the client (`fuzz_event_client`), the response parsers (`fuzz_parsers`), and the blocking masters and slaves (`fuzz_blocking`). They run with AddressSanitizer and UndefinedBehaviorSanitizer and need Clang:

```bash
CC=clang CXX=clang++ cmake -S . -B build-fuzz -DBUILD_FUZZERS=ON -DBUILD_TESTS=OFF -DBUILD_EXAMPLES=OFF
cmake --build build-fuzz -j
mkdir -p found && ./build-fuzz/fuzz/fuzz_server -max_total_time=60 found fuzz/corpus/fuzz_server
```

`fuzz/corpus` holds, for each target, a small set of inputs that reaches everything the fuzzers have reached so far (about 320 files, 50 KB). Fuzzing starts from it, in CI for a minute per target on every push. The ordinary tests replay it too (`ctest -R FuzzCorpus`), without libFuzzer, so every compiler and platform that runs the tests also runs these inputs and the checks the targets make on each. After changing what the library parses, `scripts/update_fuzz_corpus.sh` fuzzes for a while and reduces the corpus again.

### Interoperability

[INTEROP.md](INTEROP.md) lists what the library has been tested against, in CI and by hand, and has the checklist for the checks that need hardware.

`scripts/test_interop_pymodbus.py` runs this library against [pymodbus](https://github.com/pymodbus-dev/pymodbus), an independent implementation, in both directions over TCP and over RTU on virtual serial ports. It also sends the TCP server split, pipelined and simultaneous requests through plain sockets.

```bash
python3 -m venv .venv && .venv/bin/pip install pymodbus==3.17.0 pyserial==3.5
.venv/bin/python scripts/test_interop_pymodbus.py build   # needs socat for the serial part
```

### Soak

`tools/soak.cpp` puts the library under load for as long as you like, in one process: a `TcpServer` whose values another thread keeps updating, masters that write, read back and compare, a client that misbehaves in every way it can think of, and an RTU master whose device restarts four times a second. It fails on a wrong answer, on a request lost without a cause, on counters that do not add up, and if at the end more descriptors are open or clearly more memory is held than at the start.

```bash
./build/soak 600 16     # seconds, masters
```

CI runs it for half a minute on every change, also under the address, undefined-behaviour and thread sanitizers, and `.github/workflows/soak.yml` for much longer once a week.

### Latency

`bench/bench_latency` measures how long a read of ten holding registers takes from request to response: over a local socket with `TcpMaster`/`TcpSlave` and `RtuMaster`/`RtuSlave`, in memory with the core alone, and, for comparison, a plain echo of the same number of bytes over the same socket. The difference between a Modbus row and the echo row is what the library adds to a request.

```bash
cmake -S . -B build-bench -DCMAKE_BUILD_TYPE=Release -DBUILD_BENCHMARKS=ON -DBUILD_TESTS=OFF -DBUILD_EXAMPLES=OFF
cmake --build build-bench -j$(nproc)
./build-bench/bench_latency                        # --iterations N, --max-overhead-us N to fail above a limit
```

On a four-core Linux machine (medians, microseconds):

| | Median | Over the echo |
|---|---:|---:|
| Socket echo | 21 | - |
| Event-driven client, core server | 23 | 2 |
| `TcpMaster` and `TcpSlave` | 25 | 4 |
| `RtuMaster` and `RtuSlave` | 26 | 5 |
| `TcpMaster` and `TcpSlave`, over a TCP connection on the same machine | 27 | 6 |
| `TcpMaster` and `TcpServer`, likewise | 27 | 6 |
| `RtuMaster` and `TcpServer` with RTU framing, likewise | 27 | 6 |
| `TcpMaster` and `UdpServer`, in datagrams on the same machine | 26 | 5 |
| Core in memory, no socket | 0.05 | - |

The blocking classes cost a little more than the event-driven client because `TcpTransport` makes two system calls for each piece of a frame it reads (wait, then read).

`TcpServer`, which serves any number of clients, answers as quickly as a `TcpSlave` that serves one.

CI runs it on every push, puts the table in the job summary, and fails if a blocking class adds more than 250 µs to the echo (which a polling wait anywhere in the request path would). It needs Linux.

### Testing with Virtual Serial Ports

Virtual serial ports allow you to test your Modbus implementation without physical hardware.

#### Setup (Linux/WSL2)

```bash
# Install socat
sudo apt-get install socat

# Create virtual port pair
socat -d -d pty,raw,echo=0 pty,raw,echo=0
# Output: /dev/pts/2 and /dev/pts/3
```

**Keep the socat terminal open!** The ports only exist while `socat` is running.

#### Testing Your Slave

```bash
# Terminal 1: Run your slave
cd build
./example_virtual_port_test slave /dev/pts/2 9600 1

# Terminal 2: Test with external master (see below)
```

#### Testing Your Master

```bash
# Terminal 1: Run external slave (e.g., pymodbus)
# Terminal 2: Run your master
cd build
./example_virtual_port_test master /dev/pts/2 9600 1
```

### Testing with mbpoll

`mbpoll` is a command-line Modbus master tool that supports both **RTU** (serial) and **TCP**. It is ideal for testing your slave implementation.

#### Installation

```bash
sudo apt-get install mbpoll
```

#### Basic Usage

**IMPORTANT**: Always use the `-0` flag for 0-based addressing (PDU addressing)!

```bash
# Read 10 holding registers starting at address 0
mbpoll -m rtu -b 9600 -P even -a 1 -0 -r 0 -c 10 /dev/pts/3

# Write value 1234 to register 0 (value goes AFTER device)
mbpoll -m rtu -b 9600 -P even -a 1 -0 -r 0 /dev/pts/3 1234

# Read coils
mbpoll -m rtu -b 9600 -P even -a 1 -0 -r 0 -c 8 -t 1 /dev/pts/3

# Turn on coil 0 (0xFF00 = ON, 0x0000 = OFF)
mbpoll -m rtu -b 9600 -P even -a 1 -0 -r 0 -t 1 /dev/pts/3 0xFF00
```

#### Common mbpoll Options

| Option | Description | Example |
|--------|-------------|---------|
| `-m rtu` | Modbus mode | `-m rtu` |
| `-b <rate>` | Baud rate | `-b 9600` |
| `-P <parity>` | Parity: `none`, `even`, `odd` | `-P even` |
| `-a <id>` | Slave/Unit ID | `-a 1` |
| `-0` | **Use 0-based addressing (required!)** | `-0` |
| `-r <addr>` | Start address | `-r 0` |
| `-c <count>` | Number of items | `-c 10` |
| `-t <code>` | Function code: 1=coils, 2=discrete, 3=holding, 4=input | `-t 3` |
| Write values | **Positional arguments after device** | `/dev/pts/3 1234` |

#### Troubleshooting mbpoll

**"start reference out of range (0)"**: Use the `-0` flag for 0-based addressing.

**"CRC error" or "Invalid CRC"**:

- Check parity matches (`-P even` must match slave's parity)
- Verify baud rate matches exactly
- Ensure both sides use the same settings

**"Connection timeout"**:

- Verify socat is still running
- Check slave is running on the other port
- Ensure baud rate and slave ID match

#### Testing with mbpoll (TCP)

`mbpoll` can act as a Modbus TCP master. Use `-m tcp` and pass the host (and optional port) instead of a serial device:

```bash
# Read 10 holding registers from TCP slave at 127.0.0.1:502 (default port)
mbpoll -m tcp -a 1 -0 -r 0 -c 10 -1 127.0.0.1

# Specify port (e.g. 5502)
mbpoll -m tcp -a 1 -0 -r 0 -c 10 -1 -p 5502 127.0.0.1

# Write value 1234 to register 0
mbpoll -m tcp -a 1 -0 -r 0 127.0.0.1 1234
```

**Runnable TCP slave:** Build with `BUILD_EXAMPLES=ON`, then run:

```bash
./build/testable_tcp_slave 127.0.0.1 5502 1
# In another terminal:
mbpoll -m tcp -a 1 -0 -r 0 -c 10 -1 -p 5502 127.0.0.1
```

### Testing with Modbus Poll (Windows)

To test with Modbus Poll or similar Windows software:

1. **Build the library and examples** (see Building section)
2. **Use `supermb::SerialTransport`** with the COM port's name (`COM3`); `testable_slave` does
3. **Set up virtual ports** (use com0com on Windows or bridge WSL2 ports)
4. **Run testable slave**: `./testable_slave <port> <baud> <slave_id>`
5. **Connect Modbus Poll** to the serial port with matching settings:
   - Connection Type: RTU over Serial Port
   - Baud Rate: 9600 (or match your application)
   - Data Bits: 8
   - Parity: Even (or None, depending on your setup)
   - Stop Bits: 1
   - Slave ID: 1 (match your slave configuration)

### Comprehensive Test Scripts

The repository includes automated **RTU** test scripts (virtual serial ports via socat):

```bash
# Test RTU slave with mbpoll
bash scripts/test_with_mbpoll_comprehensive.sh

# Test RTU master against library's slave
bash scripts/test_master_comprehensive.sh
```

**Automated scripts** (run from the repository root after building into `build/`; CI runs all of them):

- RTU E2E: `bash scripts/test_with_mbpoll_comprehensive.sh`
- TCP E2E: `bash scripts/test_with_mbpoll_tcp.sh` (uses testable_tcp_slave)
- Master tests: `bash scripts/test_master_comprehensive.sh`
- Interoperability with pymodbus: `scripts/test_interop_pymodbus.py` (see above)

## Troubleshooting

### Build Issues

```bash
# Clean build
rm -rf build
mkdir build && cd build
cmake ..
make

# Verbose build
make VERBOSE=1
```

### Serial Port Issues

```bash
# Check available serial ports (Linux)
ls -l /dev/ttyUSB* /dev/ttyACM* /dev/ttyS*

# Check permissions
ls -l /dev/ttyUSB0

# If permission denied, add user to dialout group:
sudo usermod -a -G dialout $USER
# Then logout and login again
```

### Communication Issues

- **No Response**: Check baud rate, parity, stop bits match exactly
- **Timeout**: Increase timeout in your application or Modbus Poll settings
- **CRC Errors**: Verify serial port settings match exactly on both sides. `master.Counters().bad_frames` counts them, and `master.SetTrace()` shows the bytes (see "Seeing what happens on the line")
- **Nothing is received on RS-485, or only the first frame**: the transceiver may not be switched to sending and back; see "RS-485"
- **Every request times out after a device restarted**: see "Staying connected over TCP"
- **Wrong Slave ID**: Ensure Modbus Poll slave ID matches your slave configuration

## Versions and stability

Versions follow [Semantic Versioning](https://semver.org/spec/v2.0.0.html), and [CHANGELOG.md](CHANGELOG.md) records every change. `SUPER_MODBUS_VERSION` and `SUPER_MODBUS_VERSION_MAJOR`, `_MINOR` and `_PATCH` (`super_modbus/core/version.hpp`) say which version a program is compiled against.

**What the promise covers.** The public API is everything declared in the headers under `include/super_modbus/`, the CMake targets and options named in this file, and the pkg-config names. What goes over the wire is covered too: a new version does not change the bytes that a given call sends or the answer a given request gets, except to correct a deviation from the Modbus specification, which the changelog then lists as a fix. The files under `src/`, the test programs in `tools/` and the names of the example programs are not part of it.

**Before 1.0** (now):

- A new minor version (0.4 to 0.5) may change or remove parts of the API. Each such change is marked **Breaking** in the changelog, with what to use instead, and the larger ones have a table in this file.
- A new patch version (0.4.0 to 0.4.1) only fixes: a program that compiles against 0.4.0 compiles against 0.4.1 and behaves the same, apart from the faults fixed.
- Shared libraries of the same minor version can replace each other (`libsuper-modbus.so.0.4`); those of different minor versions cannot.

**From 1.0 on:** the API changes incompatibly only with a new major version, and what is to be removed is marked deprecated for at least one minor version first. Shared libraries of the same major version can replace each other.

**What it is built and tested with.** CI builds and tests every change with GCC 9 to 14 and Clang 14 to 18 on Linux, MSVC on Windows, MinGW-w64 (cross-compiled) and on a big-endian machine (s390x); the core as freestanding C++11 for Cortex-M0 and AVR, and as firmware on an emulated Cortex-M3 that has to stay within a flash and RAM budget; and the library with its TCP server as an ESP-IDF 5.5 component, built for the ESP32-S3 and run on an emulated ESP32. macOS is not among them: CI ran the tests there with Apple Clang up to 0.3.0, where they passed, and no longer does, because GitHub rarely had a macOS machine free. The macOS code is still there and nothing is known to be wrong with it; it is just not checked on every change. Other compilers may well work; those listed are the ones known to.

## Upgrading from 0.2

Version 0.3 moves headers and renames the CMake targets so that each of the three layers has one directory, one header and one target. Nothing was renamed inside the headers.

| 0.2 | 0.3 |
|---|---|
| `super-modbus::super-modbus-core` | `super-modbus::core` |
| `super-modbus::super-modbus-lib`, `libsuper-modbus-lib.a` | `super-modbus::super-modbus`, `libsuper-modbus.a` |
| `super-modbus::super-modbus-transports` | `super-modbus::transports` (the file is still `libsuper-modbus-transports.a`) |
| `super_modbus/rtu/rtu_master.hpp`, `tcp/tcp_slave.hpp` and the other four of that kind | `super_modbus/super_modbus.hpp`, or `super_modbus/blocking/master.hpp` and `blocking/slave.hpp` |
| `super_modbus/common/master_base.hpp`, `common/slave_base.hpp` | `super_modbus/blocking/master.hpp`, `blocking/slave.hpp` |
| `super_modbus/common/` (the rest) | `super_modbus/blocking/`, except `byte_order.hpp`, `exception_code.hpp` and `function_code.hpp`, which are in `super_modbus/core/` |
| `super_modbus/transport/byte_transport.hpp`, `memory_transport.hpp` | `super_modbus/blocking/` |
| `super_modbus/transport/tcp_transport.hpp`, `udp_transport.hpp`, `serial_transport.hpp` | `super_modbus/transports/`, or all at once: `super_modbus/transports.hpp` |

The other changes of 0.3 (transports that wait, `Result`, the event-driven client) are in [CHANGELOG.md](CHANGELOG.md).

## Upgrading from 0.1

Version 0.2 changes the API in a few places:

| 0.1 | 0.2 |
|---|---|
| Register values are `int16_t` | Register values are `uint16_t`, as on the wire. Cast where a device defines a register as signed. |
| A response succeeded if `GetExceptionCode() == ExceptionCode::kAcknowledge` | `response.IsException()`; the code of a successful response is `ExceptionCode::kNone`. `kAcknowledge` (05) is now only the Modbus exception of that name. |
| `SetException()`, `ExceptionCode::kInvalidExceptionCode` | Removed: `SetExceptionCode(code)` makes a response an exception unless `code` is `kNone` |
| `MasterBase::kDefaultTimeoutMs` | `SetTimeout()` / `GetTimeout()`, and `SetRetries()` |
| A TCP slave treats unit 0 as a broadcast and does not answer | A TCP slave answers unit 0 and 255 like its own unit id. Broadcast exists on serial lines only. |
| `hello_world()` and the `super-modbus` executable | Removed; `super_modbus/super_modbus.hpp` now includes the whole library |

## Contributing

[CONTRIBUTING.md](CONTRIBUTING.md) has what a change needs, the design rules the library keeps to, how to run the checks CI runs, the git hooks, and how a release is made. Security reports: [SECURITY.md](SECURITY.md).

## License

See LICENSE file for details.
