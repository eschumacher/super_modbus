# Modbus on an ESP32

An ESP-IDF project that makes an ESP32 board a Modbus device:

- **Modbus TCP over Wi-Fi**: a server for several clients at once, on port 502.
- **Modbus RTU over the USB port** (optional): the board's USB socket appears as a serial port on your computer, and a
  Modbus RTU master talks to the board through it. No RS-485 transceiver and no wiring.

Both serve the same data. It is written for an ESP32-S3 board with nothing attached, and runs on the other ESP32s with
Wi-Fi after `idf.py set-target`.

The Modbus part is short, because the library's TCP server runs on ESP-IDF as it does on a PC:

```cpp
supermb::TcpSlave device(1);
device.AddHoldingRegisters({0, 16});

supermb::TcpServer server(device);
server.Listen("0.0.0.0", 502);
for (;;) {
  server.Poll(supermb::kWaitForever);  // waits in lwIP for all clients at once; no polling, no sleep
}
```

The rest of `main/main.cpp` is the board: joining the network, the values the device publishes, and the USB port.

## What the device publishes

| | Address | |
|---|---|---|
| Holding registers | 0-15 | Yours to write and read back |
| Input registers | 0-1 | Seconds since start (high word, low word) |
| | 2 | Free heap in kB |
| | 3 | Wi-Fi signal strength in dBm, as a signed number (`0xFFC4` is -60) |
| | 4-7 | The board's IP address, a byte per register |
| Coils | 0-7 | Yours; coil 0 also switches a GPIO if you configure one |
| Discrete inputs | 0 | The board has an IP address |
| Device identification | | Vendor, product and version (function code 43) |

## Build and flash

You need [ESP-IDF](https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/get-started/index.html) 5.x; on
Windows its installer gives you an "ESP-IDF" command prompt in which `idf.py` works. In this directory:

```bash
idf.py set-target esp32s3
```

```bash
idf.py menuconfig
```

Under **Modbus example**, enter your Wi-Fi network and its password. Then, with the board plugged in:

```bash
idf.py build flash monitor
```

The log shows the address the board was given:

```text
I (5432) modbus: Modbus TCP server at 192.168.1.57 port 502, unit id 1
```

## Try it

With any Modbus TCP client. With [mbpoll](https://github.com/epsilonrt/mbpoll), which has a Windows build:

```bash
mbpoll -m tcp -a 1 -t 3 -r 1 -c 8 -1 192.168.1.57            # input registers 0-7
```

```bash
mbpoll -m tcp -a 1 -t 4 -r 1 -1 192.168.1.57 1234            # write holding register 0
```

With this library's own master, built on your computer as the top-level README describes. It runs its steps
against the board and says which passed:

```bash
./build/example_master tcp 192.168.1.57 502
```

## Modbus RTU over USB

Build with the second settings file, into a directory of its own:

```bash
idf.py -B build-rtu -D SDKCONFIG=build-rtu/sdkconfig -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.rtu" menuconfig
```

```bash
idf.py -B build-rtu flash
```

The board's USB port (on boards with two sockets, the one marked **USB**, not **UART**) is then a serial port that
carries Modbus RTU frames: `COM5` or the like on Windows, `/dev/ttyACM0` on Linux, `/dev/cu.usbmodem...` on macOS.
The baud rate and parity you choose on the computer make no difference, as there is no UART in between.

```bash
./build/example_master rtu COM5 115200
```

```bash
mbpoll -m rtu -a 1 -b 115200 -P none -t 4 -r 1 -c 4 -1 COM5
```

What to know about this mode:

- The log has to stay off that port, so it is on UART0 only (`sdkconfig.rtu` sets that). A board with one USB socket
  shows no log in this mode; read input registers 4-7 over USB for its IP address.
- When the chip resets, its ROM prints a few lines on the USB port before the firmware starts. A master sees them
  as noise once, and the server drops them.
- Frames are found by their content and not by the 3.5-character silence of a serial line, which USB does not
  preserve. After a damaged frame the server needs 20 ms of silence before the next one.
- Flashing still works through the same port.

## Without a board: QEMU

Espressif's QEMU runs the firmware on an emulated ESP32. It has no Wi-Fi but an Ethernet interface, which the
example uses when built with `sdkconfig.qemu`. CI runs this on every change, with real Modbus TCP clients.

```bash
python $IDF_PATH/tools/idf_tools.py install qemu-xtensa
```

Open a new ESP-IDF prompt (or run `export.sh` again) so that the emulator is on the PATH. Then:

```bash
idf.py -B build-qemu -D SDKCONFIG=build-qemu/sdkconfig -D SDKCONFIG_DEFAULTS=sdkconfig.qemu build
```

```bash
python3 test_in_qemu.py --build-dir build-qemu
```

The test starts the emulator with the board's port 502 on port 15020 of your machine, and checks: reading and
writing every kind of data, exceptions, two requests in one packet, a connection that sends something that is not
Modbus, four clients at once, a fifth client displacing the one that was silent the longest, and 300 requests in a
row with their round-trip times. Add `--master ../../../build/example_master` to run the library's own master
against it as well.

## In your own project

`components/super_modbus/` is the library as an ESP-IDF component. Copy that directory into your project's
`components/`, point `SUPER_MODBUS_ROOT` in its `CMakeLists.txt` at your copy of the library, and add
`super_modbus` to the `REQUIRES` of the component that uses it. Then include `super_modbus/transports.hpp`.

It contains the core, the masters and slaves, and the TCP and UDP transports with the TCP server, so a Modbus TCP
**client** on the ESP32 is `supermb::TcpTransport::Connect(...)` with a `supermb::TcpMaster`, as on a PC. It does
not contain `SerialTransport`, which is for the serial ports of Linux, macOS and Windows: for RS-485 on a UART,
write a `ByteTransport` on `uart_read_bytes()` and `uart_write_bytes()`, or use the core with the UART's events as
`examples/core/example_bare_metal.cpp` does with interrupts.

Settings worth knowing:

- lwIP allows 10 sockets by default (`CONFIG_LWIP_MAX_SOCKETS`), shared with everything else on the board. The
  example lets four Modbus clients in; a fifth takes the place of the one that has been silent the longest.
- The server's task has a stack of 8 kB. Requests are executed on it, so it grows with what your data model does.
- The data is shared by three tasks through a `std::mutex`, which the slave locks while it executes a request.

## What has been tested

| | |
|---|---|
| Built for the ESP32-S3 with ESP-IDF 5.5, with and without RTU over USB | CI, every change |
| Modbus TCP server on the ESP32's network stack (lwIP on FreeRTOS), emulated ESP32 with Ethernet | CI, every change |
| Wi-Fi on a board | by hand, see the [interop checklist](../../../docs/INTEROP.md) |
| RTU over USB on a board | by hand, see the same checklist |
