# Super Modbus Examples

Every example in `core/`, `blocking/` and `transports/` is built by `cmake -S . -B build -DBUILD_EXAMPLES=ON && cmake --build build`, and CI builds and runs them, so they stay in step with the library. The projects in `platforms/` are complete firmware for a kind of hardware, each with a build of its own that CI runs in an emulator.

The examples are sorted by the layer of the library they use, which is also what they include and link:

| Directory | Layer | Includes | Links |
|---|---|---|---|
| `examples/core/` | The portable core alone | `super_modbus/core/core.hpp` | `super-modbus::core` (header-only) |
| `examples/blocking/` | Masters and slaves over a transport that is not the library's | `super_modbus/super_modbus.hpp` | `super-modbus::super-modbus` |
| `examples/transports/` | Complete programs on the library's sockets and serial ports | `super_modbus/transports.hpp` | `super-modbus::transports` |

And by hardware, as projects of their own:

| Directory | What it is | Layer |
|---|---|---|
| [`examples/platforms/cortex-m/`](platforms/cortex-m/) | Firmware for a Cortex-M without an operating system: an RTU server in 7.2 kB of flash and 752 bytes of RAM. Runs in QEMU. | core |
| [`examples/platforms/esp32/`](platforms/esp32/) | An ESP-IDF project: a Modbus TCP server over Wi-Fi and an RTU server on the USB port. Runs in Espressif's QEMU. | everything |

## Where to start

| You have | Start from | Uses |
|---|---|---|
| A microcontroller, an RTOS task or any codebase with its own I/O | `core/example_bare_metal.cpp`, and `platforms/cortex-m/` for the whole firmware around it | core only (C++11, no heap, no OS) |
| An ESP32 | `platforms/esp32/` | everything |
| An event loop or an async framework, as a client | `core/example_event_loop.cpp` | core only |
| An event loop of your own, as a server for many connections | `core/example_core_tcp_server.cpp` | core only |
| Threads and your own way to send and receive bytes | `blocking/example_master_slave_loopback.cpp`, and [Transports](#transports) below | masters and slaves |
| An OS and a device to talk to | `transports/example_master.cpp` | everything |
| An OS and data to publish to many TCP clients | `transports/example_tcp_server.cpp` | everything |
| Several devices to publish behind one address, or the need to know which client asks | `transports/example_tcp_units.cpp` | everything |
| An OS and data to publish to one client, or on a serial line | `transports/example_slave.cpp` | everything |
| Devices on a serial line that TCP clients should reach | `transports/example_gateway.cpp` | core and transports |
| A flow computer, or another device with 32-bit values at one address each | `blocking/example_enron.cpp` | masters and slaves |
| No hardware at all | `core/example_core.cpp`, `blocking/example_master_slave_loopback.cpp` | |

## `examples/core/`: the core only

These include nothing but `super_modbus/core/core.hpp`. The core does no I/O: you pass it the bytes you received and the current time, and it tells you what to send.

### `example_core.cpp`

A client and a server talking through two byte buffers. The shortest complete tour of the core: a `DataModel`, a `ServerSession` and a `Client`.

```bash
./build/example_core
```

### `example_bare_metal.cpp`

An RTU server the way firmware would write it: a UART receive interrupt fills a ring buffer, a millisecond tick provides the time, and `ModbusPoll()` in the main loop feeds the session and reports the 3.5-character silence that ends an RTU frame. The four functions marked as board-specific are all there is to port. On a PC the same file simulates a master so it can run:

```bash
./build/example_bare_metal
```

It compiles for a Cortex-M0 as is (`arm-none-eabi-g++ -std=c++11 -fno-exceptions -fno-rtti -Iinclude -c examples/core/example_bare_metal.cpp`), which CI checks. [`platforms/cortex-m/`](platforms/cortex-m/) is the same file as a complete firmware for a Cortex-M3, with the board's side, start-up code, linker script and a size budget.

### `example_event_loop.cpp`

A Modbus TCP client in a single-threaded `poll()` loop on `core::Client`: three requests in flight at once, matched to their responses by transaction id, and a fourth that times out. The loop sleeps until bytes arrive or the next timeout is due, whichever comes first; the library calls back when a request has ended. The same shape fits any reactor (epoll, asio, libuv, Qt, an RTOS queue). Linux.

```bash
./build/example_event_loop
```

### `example_core_tcp_server.cpp`

A Modbus TCP server for any number of clients in one thread with `poll()`: one `ServerSession<MbapFraming>` per connection, all sharing one `DataModel`. Requests may arrive split over several reads or several to a read. Linux. This is what `TcpServer` does for you; start from it if the sockets belong to an event loop of your own.

```bash
./build/example_core_tcp_server 5502
mbpoll -m tcp -a 1 -0 -r 0 -c 10 -1 -p 5502 127.0.0.1
```

## `examples/blocking/`: masters and slaves over your own transport

`RtuMaster`, `TcpSlave` and the like read and write through a `ByteTransport` and block until they have an answer. They need no operating system, only a transport: see [Transports](#transports) for how to write one.

### `example_master_slave_loopback.cpp` (target `example_loopback`)

A master and a slave in one process joined by `MemoryTransport`. No hardware, no sockets; runs everywhere, including Windows.

```bash
./build/example_loopback
```

### `example_enron.cpp`

Registers of 32 bits at one address, as flow computers have them (Enron or Daniel Modbus): a slave with integers from 5001 and floats from 7001, and a master that reads and writes them.

## `examples/transports/`: complete programs

These use the library's own `TcpTransport`, `SerialTransport`, `TcpServer` and `UdpServer`, and build on Linux, macOS and Windows.

### `example_tcp_server.cpp`

A Modbus TCP server for many clients at once on `TcpServer`: one thread, no sockets code, and the application's own values updated between two calls of `Poll()`. It waits without a time limit, and Ctrl+C wakes it. After the port, `trace` prints every frame, and `rtu` makes it take RTU frames over TCP, as serial device servers pass them on.

```bash
./build/example_tcp_server 5502
mbpoll -m tcp -a 1 -0 -r 0 -c 10 -1 -p 5502 127.0.0.1
```

### `example_udp_server.cpp`

The same server on a UDP port, on `UdpServer`: every datagram is answered where it came from.

```bash
./build/example_udp_server 5502
```

### `example_tcp_units.cpp`

Two devices behind one port, as units 1 and 2, each with registers of its own. Every request is printed with the client that sent it; only clients on the same machine may write, and a unit that is not there is answered with exception 0x0A. The server waits without a time limit and is stopped by `Wake()`. Without arguments it shows itself at work with a client of its own.

```bash
./build/example_tcp_units                 # shows itself
./build/example_tcp_units 5502            # a server until Ctrl+C
mbpoll -m tcp -a 2 -0 -r 0 -c 2 -1 -p 5502 127.0.0.1
```

### `example_gateway.cpp`

A Modbus TCP to RTU gateway in one thread: TCP clients reach the devices on a serial line. Requests from any number of clients queue for the line, each response goes back under the transaction id its client used, a device that does not answer is reported with exception 0x0B, and unit 0 is passed on as a broadcast. It never looks inside a request, so it passes on function codes it does not know. The Modbus is the event-driven core (`core::Client<RtuFraming>` for the line, an `MbapFraming::Decoder` per client); the sockets and the serial port are the library's transports, read without waiting and watched with `poll()` through their handles. Linux.

```bash
./build/example_gateway                          # shows itself at work on a simulated line
./build/example_gateway /dev/ttyUSB0 19200 1502  # serial port, baud rate, TCP port
```

### `example_master.cpp`

A master over TCP or a serial port: sets a timeout and a retry count, reads and writes registers and coils, and shows how to tell a timeout from a device exception from a request that cannot be sent. Exits non-zero if a step fails, so it doubles as a smoke test against any device with the registers it uses.

```bash
./build/example_master tcp 127.0.0.1 5502        # address port [unit]
./build/example_master rtu /dev/ttyUSB0 9600 1   # device baud [unit]
```

### `example_slave.cpp`

A small "thermostat" over TCP on `TcpSlave`: it maps registers and coils, serves requests, and updates its own values between them.

```bash
./build/example_slave 5502
```

## Transports

For Linux, macOS and Windows the library brings its own, in the `super-modbus::transports` target (`super_modbus/transports.hpp` includes them all):

| Header | Transport |
|---|---|
| `super_modbus/transports/tcp_transport.hpp` | `TcpTransport` (a connection; `TcpTransport::Connect()`) and `TcpListener` (`Accept()`) |
| `super_modbus/transports/tcp_server.hpp` | `TcpServer`: not a transport but a whole server for many TCP clients, in Modbus TCP or RTU over TCP |
| `super_modbus/transports/udp_server.hpp` | `UdpServer`: likewise on a UDP port |
| `super_modbus/transports/udp_transport.hpp` | `UdpTransport`, client or server; use it with `TcpMaster` and `TcpSlave`, since Modbus UDP uses the TCP frame format |
| `super_modbus/transports/serial_transport.hpp` | `SerialTransport`: a serial port, 8E1 by default |

All of them wait for bytes in the operating system, so nothing sleeps and a reply is seen the moment it arrives. Their sources in `src/transports/` are also the reference for writing your own.

For any other platform or medium, write one. A transport is two functions, plus `Flush()` if it buffers what it writes:

```cpp
class MyTransport : public supermb::ByteTransport {
 public:
  // Bytes read; 0 if none arrived within timeout_ms; negative on error or when the other side closed
  int Read(supermb::core::ByteSpan buffer, uint32_t timeout_ms) override;
  // Bytes written; negative on error
  int Write(supermb::core::ByteView data) override;
};
```

`RtuMaster`/`RtuSlave` over a TCP transport gives you RTU over TCP.

## Test programs

In `tools/`, built along with the examples. Used by the scripts in `scripts/` and by CI; also handy against your own tools.

| Program | What it is | Used by |
|---|---|---|
| `testable_slave <port> [baud] [id]` | RTU slave on a serial port with a fixed register map | `scripts/test_interop_pymodbus.py`, Modbus Poll |
| `testable_tcp_slave [address] [port] [unit]` | The same over TCP | `scripts/test_with_mbpoll_tcp.sh` |
| `example_virtual_port_test <master\|slave> <port> <baud> [id]` | RTU master or slave on a serial port | `scripts/test_with_mbpoll_comprehensive.sh` |
| `test_master_comprehensive <master_port> <slave_port> <baud> <id>` | Every master function against the library's slave | `scripts/test_master_comprehensive.sh` |
| `soak [seconds] [clients]` | The library under load, with misbehaving clients and a restarting device; fails on any wrong answer or leak | CI, `.github/workflows/soak.yml` |

Without hardware, `socat -d -d pty,raw,echo=0 pty,raw,echo=0` gives you two connected virtual serial ports.

## Notes

- Register values are `uint16_t`, as on the wire. Cast to `int16_t` where a device defines a register as signed.
- Every master call returns a `Result`: the value, or why there is none in `status()` (timeout, exception, malformed response, ...) and `exception()`.
- Over TCP a server answers its own unit id and also 0 and 255, which TCP clients use to mean "the device at this address". `SetAcceptAnyUnitId(true)` answers every unit id. On a serial line, unit 0 is a broadcast: it is executed and never answered. A server with several units (`UnitTable`, `TcpServer::AddUnit()`) answers each under its own id only, and a broadcast is executed by all of them.
