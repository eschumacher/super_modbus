# Tested against

What this library has exchanged Modbus with, other than itself. "CI" means on every change; a date means by hand,
following the checklist below.

| Counterpart | Its role | Ours | Over | Last checked |
|---|---|---|---|---|
| [pymodbus](https://github.com/pymodbus-dev/pymodbus) 3.17.0 | client | `TcpServer`, `UdpServer`, `TcpSlave`, `RtuSlave` | TCP, RTU over TCP, ASCII over TCP, UDP, RTU on virtual serial ports | CI |
| pymodbus 3.17.0 | server | `TcpMaster`, `RtuMaster` | TCP, RTU on virtual serial ports | CI |
| [mbpoll](https://github.com/epsilonrt/mbpoll) 1.4 on [libmodbus](https://libmodbus.org) 3.1 | master | `RtuSlave`, `TcpSlave` | RTU on virtual serial ports, TCP | CI |
| mbpoll on libmodbus | master | the Cortex-M3 firmware in QEMU | RTU on an emulated UART | 2026-12-26, by hand |
| Plain sockets sending split, pipelined and simultaneous requests | client | `TcpServer` on Linux, and on an emulated ESP32 (lwIP) | TCP | CI |
| [esp-modbus](https://github.com/espressif/esp-modbus) on an ESP32-S3 | slave | `TcpMaster` | TCP over Wi-Fi | not yet |
| A PC's Modbus master | master | the ESP32 example on an ESP32-S3 | TCP over Wi-Fi | not yet |
| A PC's Modbus master on Windows | master | the ESP32 example on an ESP32-S3 | RTU over USB | not yet |
| A flow computer or RTU that speaks Enron (Daniel) Modbus | slave | a master's `ReadWideFloats()` and `WriteSingleWideFloat()` | TCP or RTU | not yet; function codes 3 and 6 are tested against published example frames |
| An RS-485 device | slave | `RtuMaster` with `SerialTransport` and a USB RS-485 adapter | RTU at 9600 to 115200 baud | not yet |
| [Modbus Poll](https://www.modbustools.com/modbus_poll.html) on Windows | master | `RtuSlave`, `TcpSlave` | RTU, TCP | not recorded |

The scripts behind the CI rows are `scripts/test_interop_pymodbus.py`, `scripts/test_with_mbpoll_comprehensive.sh`,
`scripts/test_with_mbpoll_tcp.sh` and `examples/platforms/esp32/test_in_qemu.py`.

If you run the library against something that is not in the table, an issue or a pull request with a row for it is
welcome, whether it worked or not.

## Checklist for the checks by hand

These need hardware, so no CI runs them. Do them before a release that changed a transport or a framing, and put
the date in the table. For each, write down what failed, with the trace (`SetTrace()`, or `example_tcp_server ...
trace`) if a frame was involved.

### 1. The ESP32 example on a board, over Wi-Fi

Needs an ESP32-S3 (or another ESP32 with Wi-Fi) and a computer on the same network.

1. Build and flash [`examples/platforms/esp32`](examples/platforms/esp32/) as its README says, and take the
   board's address from the log.
2. From the computer, run the library's master against it. Every step should pass:

   ```bash
   ./build/example_master tcp <address> 502
   ```

3. Read the input registers twice, a few seconds apart. Registers 0-1 (seconds since start) should have advanced,
   register 3 should be the signal strength (a number between about 65440 and 65510, which is -96 to
   -26 dBm), and registers 4-7 the board's address:

   ```bash
   mbpoll -m tcp -a 1 -t 3 -r 1 -c 8 -1 <address>
   ```

4. Leave a client polling once a second for ten minutes, and switch the access point off and on again in between.
   The client should get answers again by itself once the board is back on the network (a master on a
   `TcpTransport` with `SetAutoReconnect()` does; mbpoll has to be started again).
5. Connect five clients at once. The fifth is served, and the one that has been silent the longest is
   disconnected.

### 2. The ESP32 example over USB, with a master on Windows

This is also the check of `SerialTransport` on a real Windows serial port.

1. Build and flash the example with `sdkconfig.rtu`, as its README says. The board appears as a COM port.
2. On Windows, with the library built by MSVC or MinGW. Every step should pass:

   ```bash
   example_master.exe rtu COM5 115200
   ```

3. Run it ten times in a row. No step should time out. A timeout on the very first request after plugging in is
   the chip's start-up text arriving first, and is expected once.
4. The same from Linux or macOS, where the port is `/dev/ttyACM0` or `/dev/cu.usbmodem...`.

### 3. Our master against Espressif's Modbus stack

The other direction: [esp-modbus](https://github.com/espressif/esp-modbus) as the device, this library as the
master.

1. In ESP-IDF, build and flash `examples/protocols/modbus/tcp/mb_tcp_slave` (`idf.py set-target esp32s3`, then
   the Wi-Fi network under "Example Connection Configuration" in `idf.py menuconfig`). Its log shows the address.
2. Run the library's master against it, and note which steps pass:

   ```bash
   ./build/example_master tcp <address> 502
   ```

   Reading and writing registers and coils should pass. A step that the device answers with exception 1 is a
   function code that stack does not implement, which is its right; a timeout, or a value that reads back
   differently, is a fault to look into.
3. Its registers 0-7 hold four 32-bit floats. Read them with `ReadFloats()` (or `mbpoll -t 4:float`) and compare
   with the values in the example's log, to check the word order: `WireFormatOptions` is where to change it.

### 4. RS-485

Needs a USB RS-485 adapter and a Modbus RTU device, or two adapters wired A to A and B to B.

1. With two adapters: run `./build/testable_slave <port> 19200 1` on one and
   `./build/example_master rtu <port> 19200` on the other. Every step should pass.
2. Repeat at 9600 and 115200 baud.
3. With a transceiver whose direction is switched by RTS, call `SerialTransport::SetRs485()` as the README's
   "RS-485" section describes, with `Rs485Mode::kDriver` and with `kRts`, and check with a scope or a second
   adapter that the last byte of a request is not cut off and the first byte of the reply is not missed.
4. Unplug the adapter while a master is polling. The master should report an error for each request, not hang,
   and work again after the port has been opened anew.
