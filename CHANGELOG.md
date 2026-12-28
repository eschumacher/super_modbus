# Changelog

Notable changes to this project. The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and
versions follow [Semantic Versioning](https://semver.org/spec/v2.0.0.html). Until 1.0.0 a new minor version may
change the API; the "Changed" and "Removed" sections say how.

## [0.5.0] - 2026-12-28

### Added

- **`TcpServer` speaks ASCII over TCP**: `server.SetFraming(TcpFraming::kAscii)`, for the masters that reach
  serial devices which speak Modbus ASCII through a TCP connection. Unit ids, the request function, late replies,
  the trace and the counters work as with RTU over TCP. A frame begins at its colon, so what lies between two
  frames is skipped. `example_tcp_server [port] ascii` runs one, and pymodbus is run against it in CI.
- **Enron (Daniel) Modbus: registers of 32 bits at one address**, called wide registers here. The quantity of a
  request counts values, and each takes four bytes, also in a write with function code 6. They work on every
  framing and transport, next to registers of 16 bits in the same device.
  - Masters: `ReadWideHoldingRegisters()`, `ReadWideInputRegisters()`, `WriteSingleWideRegister()`,
    `WriteMultipleWideRegisters()`, `ReadWideFloats()`, `WriteSingleWideFloat()` and `WriteMultipleWideFloats()`.
  - Slaves: `AddWideHoldingRegisters()`, `AddWideInputRegisters()` and setters and getters for integers and floats.
  - Core: requests of the same names in `core::Request`, with `core::Reply::WideRegisters()`; and for a server,
    `IsWideHoldingRegister()`, `IsWideInputRegister()`, `ReadWideHoldingRegisters()`, `ReadWideInputRegisters()` and
    `WriteWideHoldingRegisters()` in `core::DataModel`. A model that does not override them has none, as before.
  - `core::RtuFraming::Decoder::SetWideWrites()`, for programs that use the decoder on its own: an RTU frame with
    function code 6 does not say how long it is. Clients, sessions, slaves and `TcpServer` do this themselves.
  - `core::FloatToBits()` and `core::BitsToFloat()`, and `examples/blocking/example_enron.cpp`.
  - What it costs: 440 bytes of flash and 8 of RAM in the Cortex-M example, which does not use it (7200 and 752 bytes
    now), so its flash budget is 7424 bytes instead of 7168. No measurable change in latency.
- `kMaxTcpServerFrame` (`super_modbus/transports/tcp_server.hpp`): the largest frame a `TcpServer` reads or
  writes in any framing.

### Changed

- **The frame a `TcpServer` send function is shown (`SetOnSend()`) has room for `kMaxTcpServerFrame` bytes,
  513**, where it had room for `core::MbapFraming::kMaxAduSize`, 260. A function that relied on 260 goes on
  working; one that fills the room it is given writes more.
- **Breaking**, only for a framing class of your own, given to `core::Client` or `core::ServerSession` in place of
  `RtuFraming`, `AsciiFraming` or `MbapFraming`: its `Decoder` needs `SetWideWrites(function, context)`. It may do
  nothing if the frames say how long they are.

### Fixed

- The README and the comments said that `ReadFloats()` and `ByteOrder::LittleEndian` are what Enron Modbus uses.
  They are not: `ReadFloats()` reads two registers of 16 bits per float, and Enron devices send the high byte first.
  Neither has changed. For Enron devices, use the calls above.

## [0.4.0] - 2026-12-27

### Added

- **`TcpServer` speaks RTU over TCP**: `server.SetFraming(TcpFraming::kRtu)`, for the masters that reach serial
  devices through a TCP connection that passes RTU frames on unchanged. Units, clients, the request function,
  late replies, the trace and the counters work as with Modbus TCP. A unit id is an address on a line: each unit
  answers to its own id only, and unit 0 is a broadcast. Bytes that are no frame are skipped and not a reason to
  disconnect.
- **`UdpServer`** (`super_modbus/transports/udp_server.hpp`): a Modbus server on a UDP port, for one unit or
  many, that answers every datagram where it came from. `Bind()`, `Poll()`, `Wake()` and `CanWake()`,
  `AddUnit()` and `RemoveUnit()`, `CurrentClient()` (the sender's address and port, as `UdpClient`),
  `SetTrace()`, `Counters()` and `Stats()` (`UdpServerStats`).
- **`UdpServer` asks before it answers, and can answer later**, as `TcpServer` does: `SetOnRequest()` has a
  function asked about every request (`UdpRequest`), which returns `Execute()`, `Refuse(exception)`, `Ignore()` or
  `Later()`; `Reply()` and `ReplyException()` answer a request that was put off, at the address it came from
  (`UdpRequestId`, from `UdpRequest::Id()`); and `SetOnSend()` shows every reply before it is sent, to change or
  drop it, for testing clients against a server that misbehaves. `Poll()` counts a request that was put off among
  those it served.
- `examples/transports/example_udp_server.cpp`, and `example_tcp_server [port] rtu` for RTU over TCP. pymodbus
  is run against both in CI, and the latency benchmark has a row for each.
- **Several units behind one server.** A server answers for any number of unit ids, each with data of its own:
  what a gateway, a data concentrator or a simulated site has to do on one port or one serial line.
  - Core: `core::UnitTable<N>` holds up to N units without a heap (`units.Add(1, pump)`), and
    `ServerSession<Framing>(units)` serves them: a request goes to the unit its frame names, and a serial
    broadcast is carried out by all of them. `core::UnitMap` is the interface to implement for a lookup of your
    own, `core::Unit` one device, and `core::ServeAdu()` has an overload that takes a `UnitMap`.
  - `TcpServer`: a server made with `TcpServer()` gets its units from `AddUnit(unit_id, model)` and
    `AddUnit(slave)`; `RemoveUnit()` and `Units()` go with them. Units can be added and removed while clients are
    connected.
- **Who is asking.** Every client of a `TcpServer` has a number and its address (`TcpClient`).
  `SetOnDisconnect()` tells who left and why (`TcpDisconnect`), `CurrentClient()` says inside a trace function or
  a data model whose request is being served, and `Disconnect(id)` ends a client's connection.
- **A function that is asked about every request** before a unit sees it: `ServerSession::SetOnRequest()` and
  `TcpServer::SetOnRequest()`. It is told the unit, the function code and the PDU (`TcpServer`: and the client),
  and returns a `core::RequestDecision`: `Execute()`, `Refuse(exception)`, `Ignore()` or `Later()`. That is where
  to log who asks for what, to let only some clients write, and to answer for units that are not there.
- **Replies that are given later.** A request that the function put off with `Later()` is answered when its answer
  is there, with `ServerSession::EncodeReply()` and `EncodeException()`, or `TcpServer::Reply()` and
  `ReplyException()`; every other request is served meanwhile. For gateways and anything else that has to ask
  before it can answer.
- **`TcpServer::Wake()`** ends the wait of `Poll()` from any thread and, on POSIX systems, from a signal handler,
  so that a server can wait without a time limit (`Poll(kWaitForever)`) and still be stopped at once, or be handed
  the answer to a request it put off. A server that listens holds one UDP socket on the loopback address for
  it; `CanWake()` says whether the system gave it one.
- `TcpServer::SetOnSend()`: a function that is shown every frame just before it is sent and may change or drop
  it. It is for tools that test clients against a server that misbehaves.
- `examples/transports/example_tcp_units.cpp`: two units behind one port, every request printed with the client
  that sent it, writes for clients on the same machine only, stopped by `Wake()`
- `ServerCounters::deferred`, `TcpServerStats::disconnected`, `ServeResult::kDeferred`
- **`examples/platforms/cortex-m`**: the core as a complete firmware for a Cortex-M3 without an operating system or
  a vendor library: the RTU server of `examples/core/example_bare_metal.cpp`, unchanged, with the board's side
  (UART and timer interrupts), start-up code and a linker script. 6.5 kB of flash and 720 bytes of RAM. CI builds
  it, holds it to a flash and RAM budget, and runs it in QEMU, where a test exchanges Modbus frames with it over
  the emulated UART.
- **`examples/platforms/esp32`**: an ESP-IDF project for the ESP32-S3 and the other ESP32s with Wi-Fi: a Modbus
  TCP server over Wi-Fi with `TcpServer`, and optionally a Modbus RTU server on the chip's USB port. It contains
  the library as an ESP-IDF component to copy into a project. CI builds it for the ESP32-S3 and runs it on an
  emulated ESP32, where Modbus TCP clients and the library's own master talk to it on the chip's network stack.
- **The TCP and UDP transports and `TcpServer` build and run on ESP-IDF** (lwIP), as they do on Linux, macOS and
  Windows. `SerialTransport` does not: it is for the serial ports of those three.
- [SECURITY.md](SECURITY.md): how to report a vulnerability, what counts as one, and what Modbus itself leaves
  open. [CONTRIBUTING.md](CONTRIBUTING.md): what a change needs and the rules the library keeps to, with the build,
  formatting, git hook and release instructions that were in the README.
- [INTEROP.md](INTEROP.md): what the library has been tested against, in CI and by hand, and a checklist for the
  checks that need hardware.
- A test that `TcpServer` turns keepalive on for the connections it accepts, with the times given to
  `SetKeepAlive()`

### Changed

- **`TcpServer::AcceptFunction` takes the client as a `TcpClient`**, not its address and port:
  `bool Accept(void *context, const TcpClient &client)`. `client.address` and `client.port` are what the two
  arguments were.
- **A unit's communication event counter and log** (function codes 11 and 12) are kept per unit, over all clients
  of a `TcpServer`; they were kept per connection, so that each client saw only its own requests counted.
- The core's server is larger for being able to do the above, also where it is not used: the Cortex-M3 firmware
  in `examples/platforms/cortex-m` went from 6464 to 6760 bytes of flash and from 720 to 744 bytes of RAM (its
  budgets are 7168 and 768).
- `TcpServer::Close()` is no longer `noexcept`: it calls the function given to `SetOnDisconnect()`.
- `TcpServer::Poll()` counts the requests its request function put off among those it returns.
- `examples/transports/example_tcp_server.cpp` waits without a time limit and is woken by its signal handler; it
  polled every 100 ms to notice Ctrl+C.
- **CI no longer builds or tests on macOS.** GitHub rarely had a macOS runner free, and a job that does not run
  shows as a failure. The macOS code of the transports is unchanged, and the tests last ran and passed there on
  the change before this one (`5683c0f`); from here on, macOS is supported as far as somebody has tried it.
- `ctest` runs the tests named `Threads.*` one at a time, with no other test beside them: they keep several
  processors busy on purpose.

### Fixed

- **A frame that has arrived is used, however late it is read.** A blocking master reported `kTimeout`, and a
  blocking slave dropped the request, when the time limit ran out between two reads of a frame that was already
  waiting in the transport: a busy machine can take that long. The slave then also left the rest of the frame
  behind, for its next call to take for the start of a request. Both now take what is waiting, without waiting
  for more, before they give up; a frame whose rest is not there still ends as before. Found when two tests with
  time limits of 5 and 10 ms failed now and then under ThreadSanitizer on a busy machine.
- Tests that passed or failed by how fast the machine was. Two of them (`Threads.*`) counted how often a value was
  updated in 100 ms, and failed in CI's ThreadSanitizer and macOS jobs when the tests beside them took the
  processors. They now wait until what they check has happened, with a limit of 30 s that only a real fault
  reaches.

## [0.3.0] - 2026-12-26

### Added

- **`TcpServer`** (`super_modbus/transports/tcp_server.hpp`): a Modbus TCP server for many clients at once, in one
  thread and without a line of sockets code: `TcpServer server(slave); server.Listen("0.0.0.0", 502);` and
  `server.Poll(100)` in a loop. It serves a slave's registers or a `core::DataModel` of your own, disconnects
  clients that send something else than Modbus, lets a client that does not read its replies hold up nobody, frees
  the connections of clients that are gone (keepalive, `SetIdleTimeout()`), replaces the most silent client when
  full (`SetMaxClients()`), asks an accept function of yours who may connect, and has trace, counters and
  connection statistics. `SlaveBase::Model()` gives out a slave's data for it.
- `examples/transports/example_tcp_server.cpp`
- **pkg-config** files for the three layers (`super-modbus-core`, `super-modbus`, `super-modbus-transports`), a
  version header (`super_modbus/core/version.hpp`: `SUPER_MODBUS_VERSION` and its parts), and shared libraries with
  a version (`-DBUILD_SHARED_LIBS=ON`: `libsuper-modbus.so.0.3`)
- **`SlaveBase::SetMutex()`** (and `RegisterBank::SetMutex()`): lets other threads read and update a slave's values
  while one thread serves it, behind `Poll()` or a `TcpServer`. The slave locks the mutex only while it executes a
  request, never while it waits for one.
- Tests of the rules about threads with real threads (`test/transports/test_threads.cpp`), a CI job that runs the
  whole suite under ThreadSanitizer, and `tools/soak`: the library under load for as long as wanted, with clients
  that misbehave and a device that keeps restarting, run briefly by CI on every change and for longer once a week
  (`.github/workflows/soak.yml`)
- **Tracing and counters**, for finding out what a link is doing. `SetTrace(function, context)` on `core::Client`,
  `core::ServerSession`, the masters and the slaves reports every frame sent and all bytes received to a function
  of yours; `TracePrinter` (`blocking/trace_printer.hpp`) is one that prints them, a line per frame. `Counters()`
  says how requests ended (`core::ClientCounters`: ok, exceptions, timeouts, malformed, ...) and what a server did
  with what it received (`core::ServerCounters`), including `bad_frames`: the times bytes were dropped as no valid
  frame, which the decoders now count (`Decoder::Errors()`). No heap, and no cost to speak of when unused.
- **`TcpTransport::SetAutoReconnect()`, `Reconnect()`, `SetKeepAlive()` and `Connects()`**: a master on a
  `TcpTransport` can recover by itself when a device restarts, and notices a peer that has gone without closing the
  connection. Reconnecting happens inside the next write and never waits between attempts. A transport made by
  `Connect()` remembers where to, also when the connection could not be made.
- **RS-485 direction control**: `SerialTransport::SetRs485()` with `Rs485Mode::kDriver` (the kernel's RS-485 mode on
  Linux, the driver's RTS toggle on Windows) or `Rs485Mode::kRts` (the transport sets RTS around each write), with
  polarity and delays. Tested against a recorded line and at the level of system calls, not yet on a transceiver.
- **`super-modbus-transports`**: an optional library with `TcpTransport`, `TcpListener`, `UdpTransport` (client and
  server) and `SerialTransport` for Linux, macOS and Windows, installed with the rest
  (`super-modbus::transports`). They wait in the operating system, never sleep, set `TCP_NODELAY`, and
  give out their socket for your own event loop. `-DSUPER_MODBUS_TRANSPORTS=OFF` leaves it out. The serial port for
  Windows is compiled in CI but, for want of a port there, not run.
- `cmake/toolchains/mingw-w64-x86_64.cmake`, and a CI job that cross-compiles the library, the transports and the
  examples for Windows with MinGW-w64
- `fuzz/corpus`: for each fuzz target, a small set of inputs that reaches everything the fuzzers have reached.
  Fuzzing starts from it, the tests replay it with any compiler (`ctest -R FuzzCorpus`, `fuzz/replay_main.cpp`),
  and `scripts/update_fuzz_corpus.sh` renews it.
- `cmake/toolchains/s390x-linux-gnu.cmake`, and a CI job that runs the tests on this big-endian target under QEMU
- Tests for the branches of the core that none reached (94.7% to 98.9%), and a CI check that fails below 97%
- **Read Device Identification** (function code 43, MEI type 14), in the core and in the blocking classes:
  `core::Request::ReadDeviceIdentification()` and `Reply::DeviceId()`, `DataModel::ReadDeviceIdObject()`,
  `master.ReadDeviceIdentification()` (which follows "more follows" until it has everything),
  `master.ReadDeviceIdentificationObject()` and `slave.SetDeviceIdentification()`. The server does categories,
  responses that continue in the next one and requests for single objects itself; a model only hands out its
  objects. RTU receivers find the end of these frames from their content, like for every other known function code.
- `examples/example_gateway.cpp`: a Modbus TCP to RTU gateway in one thread, on the event-driven client
- `SerialTransport::Handle()`, and `Buffered()` on all three transports, for use in an event loop
- **Event-driven client** in the core (`core::Client`, `core::Request`, `core::Reply`): start a request, hand over
  the bytes that arrive and the time, and hear how it ended through a callback or by polling. It never sleeps or
  waits, reports a response with the byte that completes it, and tells you when the next timeout is due. Over TCP
  and UDP several requests can be outstanding at once and are matched by transaction id.
- `Status::kBusy`
- `examples/example_event_loop.cpp`, and the fuzz target `fuzz_event_client`
- `bench/bench_latency`: measures request-to-response latency against a plain socket echo (`-DBUILD_BENCHMARKS=ON`)
- This changelog, and release and documentation workflows that run when a version tag is pushed
- `slave.Poll(transport, wait_ms)`: wait up to `wait_ms` for a request, so a thread that serves requests needs no
  sleep
- `PollingTransport`, for platforms that have nothing to wait on
- `Result<T>` (`blocking/result.hpp`)
- Thread-safety of masters and slaves is documented

### Changed

- **Breaking: one directory, one header and one CMake target per layer.** The core is `include/super_modbus/core/`
  (and no longer needs three headers from elsewhere, so that directory can be copied on its own), the masters and
  slaves are `include/super_modbus/blocking/`, and the transports `include/super_modbus/transports/`; include
  `super_modbus/core/core.hpp`, `super_modbus/super_modbus.hpp` or the new `super_modbus/transports.hpp`. The
  targets are `super-modbus::core`, `super-modbus::super-modbus` (was `super-modbus-lib`; the file is now
  `libsuper-modbus.a`) and `super-modbus::transports`. The six headers that held one alias each
  (`rtu/rtu_master.hpp` and the like) are gone: `RtuMaster` and the others are declared with their classes. The
  README has the table of what moved where ("Upgrading from 0.2").
- Examples are sorted by layer into `examples/core/`, `examples/blocking/` and `examples/transports/`; the programs
  that the test scripts use moved to `tools/`. `example_tcp_server` is now the one on `TcpServer`; the one on the
  core alone is `example_core_tcp_server`.
- `core::ServeAdu()` takes an optional `ServerCounters *` as its last argument
- **Breaking:** `MasterBase` has three more pure virtual functions (`SetTrace()`, `Counters()`, `ResetCounters()`).
  `BasicMaster` implements them; only a master class of your own derived from `MasterBase` has to
- A `TcpTransport` that has been moved from, or whose `Connect()` failed, is still closed, but one whose `Connect()`
  failed can now be connected later with `Reconnect()`
- **Breaking: transports wait, the library no longer sleeps.** `ByteTransport` is now
  `int Read(core::ByteSpan buffer, uint32_t timeout_ms)`, `int Write(core::ByteView data)` and an optional
  `Flush()`. `Read()` waits up to `timeout_ms` for the first byte (0 = do not wait, `kWaitForever` = no limit) and
  returns a negative number when the other side has closed the connection. `HasData()` and `AvailableBytes()` are
  gone, as are `ByteReader`, `ByteWriter` and their headers: include `blocking/byte_transport.hpp`. The blocking
  classes used to ask the transport again every millisecond; now a reply is processed the moment the transport
  returns it. Measured with `bench/bench_latency`, a Modbus TCP request over a local socket went from about
  1,100 µs to about 27 µs (a plain socket echo takes about 21 µs).
- **Breaking: C++17 instead of C++20** for the blocking classes. Their interfaces take `core::Span<T>`,
  `core::ByteView` and `core::ByteSpan` where they took `std::span`; containers and arrays still convert
  implicitly, but `std::span` arguments do not.
- **Breaking: master calls return a `Result`.** `Result<T>` holds the value or the reason there is none:
  `if (result)`, `*result`, `result.status()`, `result.exception()`. Reads return `Result<std::vector<...>>` where
  they returned `std::optional`, writes return `Result<void>` where they returned `bool` (so `bool ok = master.Write...`
  needs `.ok()`). `GetLastStatus()` and `GetLastException()` are gone: a failure is reported by the call that failed.
- **Breaking: one request type for every protocol.** `master.Execute(core::Request)` sends any request, typed
  (`core::Request::ReadHoldingRegisters(...)`) or built from bytes (`core::Request::Pdu(unit_id, pdu)`), and returns
  the response PDU. It replaces `SendRequest()` and `ReceiveResponse()`. A device exception is a failed `Result`
  with status `kException`, as for the typed calls, where `SendRequest()` returned a response object.
- **Breaking: `RtuMaster`, `AsciiMaster`, `TcpMaster`, `RtuSlave`, `AsciiSlave` and `TcpSlave` are aliases** of
  `BasicMaster<Framing>` and `BasicSlave<Framing>`, so every protocol has exactly the same interface.
  `SetAcceptAnyUnitId()` is available on every slave.
- **Breaking: `slave.ProcessPdu(request_pdu)`** returns the response PDU and replaces `Process(request)`.
- **Breaking: `master.Diagnostics()`** returns the data field of the response, without the sub-function code in
  front of it.
- `TcpMaster` numbers its requests itself, starting at 1; a response to a request that timed out is recognized by
  its transaction id and dropped, also when it arrives in the middle of a later exchange.
- `MemoryTransport::GetWrittenData()` returns a `core::ByteView`. `HasData()` and `AvailableBytes()` remain on
  `MemoryTransport` itself for tests.
- **Breaking:** a request with function code 43 and MEI type 14 no longer reaches `DataModel::HandleCustom()`: the
  server answers it from `ReadDeviceIdObject()`. Other MEI types still do.
- The example slaves no longer sleep between requests.
- The git hooks format and check only with the clang-format version the repository is formatted with
  (`.clang-format-version`, which CI installs too), and say so when yours is another one: other versions format
  some code differently, and the hooks then complained about, or changed, files that were fine. The pre-push hook
  checks the commits the remote does not have yet, where it checked every file when a tag was pushed.
  `scripts/setup-git-hooks.sh` points git at `.githooks` instead of linking the hooks, which made copies on Windows.
- CI: the spell check and the latency limit could not fail, because both steps piped their output into `tee`
  and reported its result. Both now fail when they should.
- The blocking examples use the transports of `super-modbus-transports` and build on macOS and Windows too.

### Removed

- **Breaking:** `RtuRequest`, `TcpRequest`, `ModbusRequest`, `RtuResponse`, `TcpResponse`, `ModbusResponse`,
  `RtuFrame`, `TcpFrame` and `AsciiFrame`, with their headers. Requests are `core::Request`; frames are encoded and
  decoded by `core::RtuFraming`, `core::AsciiFraming` and `core::MbapFraming`. With them go the request setters
  that stopped the program with `assert` when called for the wrong function code.
- **Breaking:** `core::ClientSession`. `core::Client` does everything it did, and is what the blocking masters are
  built on.
- **Breaking:** `TcpMaster::GetNextTransactionId()`, `ByteReader`, `ByteWriter`
- The fuzz targets `fuzz_frames` and `fuzz_client`. `fuzz_blocking` fuzzes the blocking masters and slaves, and
  `fuzz_parsers` the response parsers; `fuzz_event_client` already covered the client.

### Fixed

- The documentation told you to share a slave between threads by locking a mutex around `Poll()`. The serving thread
  then holds the mutex nearly all the time, and a thread that wants to update a value got it a few times a second.
  Use `SetMutex()` (above) instead; the documentation now says so.
- A blocking master whose timeout ran out while it was still writing the request (a long frame on a slow serial
  line, a busy machine) reported `kTimeout` without looking whether the response had arrived. It now takes what
  is waiting in the transport, without waiting for more, before it says how the request ended. Found when a test
  with a 5 ms timeout failed once under Valgrind.

## 0.2.0 - 2026-12-25

Never tagged.

### Added

- **Portable core** (`super_modbus/core/core.hpp`): one implementation of the protocol for RTU, ASCII and TCP/UDP.
  Header-only C++11 with no heap, exceptions, RTTI, threads, clock or I/O: you pass in received bytes and the time,
  and get back bytes to send. Servers expose their data through `core::DataModel`.
- `GetLastStatus()` and `GetLastException()` on masters: why a call failed (timeout, exception, malformed response,
  ...)
- `SetTimeout()` / `GetTimeout()` and `SetRetries()` / `GetRetries()` on masters
- `TcpSlave::SetAcceptAnyUnitId()`
- `super_modbus/super_modbus.hpp` includes the whole library
- `find_package(super-modbus)` support, with the targets `super-modbus::super-modbus-core` and
  `super-modbus::super-modbus-lib`
- Fuzz targets (`-DBUILD_FUZZERS=ON`), an interoperability script against pymodbus, and the options
  `SUPER_MODBUS_WARNINGS_AS_ERRORS` and `BUILD_FUZZERS`
- Examples: `example_core`, `example_bare_metal`, `example_tcp_server`

### Changed

- **Register values are `uint16_t`** instead of `int16_t`
- **A successful response has `ExceptionCode::kNone`**, and `IsException()` says whether the device refused.
  `kAcknowledge` (05) is only the Modbus exception of that name.
- **A TCP slave answers unit id 0 and 255** like its own id. Broadcast exists on serial lines only.
- **Wire formats now follow the specification** (V1.1b3) on every transport:
  - 11 Get Comm Event Counter: two-byte status
  - 12 Get Comm Event Log: byte count, two-byte status, one byte per event, newest first
  - 17 Report Server ID and 23 Read/Write Multiple Registers: the response carries a byte count
  - 20 Read File Record: reference type in requests; no file or record numbers in responses
  - 24 Read FIFO Queue: the byte count includes the FIFO count
- A quantity of 0, or one beyond the protocol limit, is answered with "illegal data value"
- A write only succeeds if the response echoes the request
- A timeout of 0 waits forever, on every transport
- `ReadFileRecord()` returns `FileRecordMap`
- Tests and examples are off by default when the project is used as a subproject, and tests build in every build
  type
- The test target is `super_modbus_tests` (the program is still `test/run_tests`)

### Removed

- `SetException()`, `ExceptionCode::kInvalidExceptionCode`, `MasterBase::kDefaultTimeoutMs`
- `hello_world()`, `main.cpp` and the `super-modbus` executable
- The `std::hash<std::pair>` specialisation

### Fixed

- RTU frames that the transport split or joined were dropped
- Device exception 05 was reported as success
- A short request aborted the process in `TcpSlave`
- `AddHoldingRegisters()` never returned for a span ending at address 65535
- `Diagnostics()`, `GetComEventLog()` and `ReadFileRecord()` accepted malformed responses
- `testable_slave` never opened its serial port
- The UDP example transport lost most of each datagram

## 0.1.0

The first version. Never tagged.

[0.5.0]: https://github.com/eschumacher/super_modbus/releases/tag/v0.5.0
[0.4.0]: https://github.com/eschumacher/super_modbus/releases/tag/v0.4.0
[0.3.0]: https://github.com/eschumacher/super_modbus/releases/tag/v0.3.0
