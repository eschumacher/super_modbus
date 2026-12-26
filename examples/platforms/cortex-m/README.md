# Modbus RTU server on a Cortex-M

A complete firmware for a microcontroller, without an operating system or a vendor library: a Modbus RTU server
(slave) with sixteen holding registers and a coil, on the portable core of the library.

It is written for the TI Stellaris LM3S6965, a Cortex-M3, because QEMU emulates that chip: CI builds the firmware,
runs it and talks Modbus to it on every change, and you can do the same without a board.

| | |
|---|---|
| Flash | 6.5 kB, of which the Modbus server and the device's data are 5.7 kB |
| RAM | 720 bytes, plus the stack (1 kB reserved) |
| Heap, exceptions, RTTI | none |
| Language | C++11 |

The numbers are for `arm-none-eabi-g++ 13.2 -Os`. The build prints them, and the test `size_budget` fails when they
grow beyond the budget in `CMakeLists.txt`.

## What is in here

| File | What it is |
|---|---|
| `../../core/example_bare_metal.cpp` | The Modbus server: the device's data, the receive ring and the main-loop function. The same file runs against a simulated board on a PC. |
| `board.cpp` | The board's side: UART and timer set-up, the two interrupt handlers, `main()` |
| `startup.cpp` | The vector table and what runs before `main()` |
| `lm3s6965.ld` | The linker script: where flash and RAM are |
| `toolchain.cmake`, `CMakeLists.txt` | The build |
| `test_in_qemu.py` | Runs the firmware in QEMU and exchanges Modbus frames with it |
| `check_size.py` | Reports flash and RAM, and enforces the budget |

## Build and run

You need the GNU Arm Embedded toolchain, and QEMU to run it without a board. On Debian and Ubuntu:

```bash
sudo apt-get install gcc-arm-none-eabi libstdc++-arm-none-eabi-newlib qemu-system-arm
```

From the root of the repository:

```bash
cmake -S examples/platforms/cortex-m -B build-cortex-m
cmake --build build-cortex-m
ctest --test-dir build-cortex-m --output-on-failure
```

To talk to it yourself, give the emulated UART a pseudo-terminal. QEMU prints its name:

```bash
qemu-system-arm -M lm3s6965evb -nographic -monitor none -serial pty -kernel build-cortex-m/firmware.elf
```

and any Modbus master can use it, for example [mbpoll](https://github.com/epsilonrt/mbpoll) in a second terminal:

```bash
mbpoll -m rtu -a 1 -b 19200 -P even -t 4 -r 3 -1 /dev/pts/N 4660    # write register 3
mbpoll -m rtu -a 1 -b 19200 -P even -t 4 -r 1 -c 4 -1 /dev/pts/N    # read registers 1 to 4
```

## On your microcontroller

The Modbus part does not change. What a board has to provide is in `board.cpp`, and it is three things:

1. `BoardUartWrite()`: send bytes out of the UART. On RS-485, switch the driver to transmit around it.
2. Call `OnUartByte()` from the UART's receive interrupt, for each byte.
3. Call `OnTick()` from a timer interrupt every millisecond.

and a main loop that calls `ModbusPoll()`. Here it sleeps (`wfi`) until the next interrupt, so nothing is polled.

To port it, replace `board.cpp` and the linker script with your board's (or keep your vendor's start-up code and
project, and add `example_bare_metal.cpp` and the include path to it), and set `-mcpu` in `toolchain.cmake`. Then
change the `Device` class in `example_bare_metal.cpp` into your device's data.

Two things in `board.cpp` are worth copying even if nothing else is:

- The receive interrupt is acknowledged before the bytes are read, not after. Acknowledged after, a byte that arrives
  in between is left waiting until the next one comes, and a frame's last byte waits for ever.
- The UART's FIFO is off, so that the time of the last byte is known to the millisecond: the silence after it is
  what ends a Modbus RTU frame.
