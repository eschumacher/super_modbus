/**
 * @file board.cpp
 * @brief The board's side of the bare-metal Modbus RTU server, for a Cortex-M3 (TI Stellaris LM3S6965)
 *
 * The Modbus part is examples/core/example_bare_metal.cpp, unchanged: this file adds what that one asks a board
 * for. That is the whole port:
 *
 *   BoardUartWrite()     send bytes out of the UART
 *   UART0 interrupt  ->  OnUartByte()
 *   SysTick, 1 ms    ->  OnTick()
 *   main()               sets the UART and the timer up, then calls ModbusPoll() and sleeps until the next interrupt
 *
 * Nothing here comes from a vendor library: the registers are written out, so the file is complete and the firmware
 * runs as it is in QEMU (`qemu-system-arm -M lm3s6965evb`), which CI does on every change. For another
 * microcontroller, replace this file and the linker script.
 */

#include <stddef.h>
#include <stdint.h>

// From examples/core/example_bare_metal.cpp
void OnUartByte(uint8_t byte);
void OnTick();
void ModbusPoll();
void BoardUartWrite(const uint8_t *data, size_t size);

namespace {

volatile uint32_t &Register(uint32_t address) {
  return *reinterpret_cast<volatile uint32_t *>(address);
}

// System control: clocks for the peripherals
constexpr uint32_t kSysctlRcgc1 = 0x400FE104;  // bit 0: UART0
constexpr uint32_t kSysctlRcgc2 = 0x400FE108;  // bit 0: GPIO port A
// GPIO port A: PA0 is U0RX, PA1 is U0TX
constexpr uint32_t kGpioAAfsel = 0x40004420;
constexpr uint32_t kGpioADen = 0x4000451C;
// UART0, an ARM PL011
constexpr uint32_t kUart0 = 0x4000C000;
constexpr uint32_t kUartData = kUart0 + 0x000;
constexpr uint32_t kUartFlags = kUart0 + 0x018;
constexpr uint32_t kUartIntegerBaud = kUart0 + 0x024;
constexpr uint32_t kUartFractionalBaud = kUart0 + 0x028;
constexpr uint32_t kUartLineControl = kUart0 + 0x02C;
constexpr uint32_t kUartControl = kUart0 + 0x030;
constexpr uint32_t kUartInterruptMask = kUart0 + 0x038;
constexpr uint32_t kUartInterruptClear = kUart0 + 0x044;
constexpr uint32_t kUartFlagTxFull = 1U << 5;
constexpr uint32_t kUartFlagRxEmpty = 1U << 4;
constexpr uint32_t kUartInterruptRx = 1U << 4;
// The core's own peripherals
constexpr uint32_t kSysTickControl = 0xE000E010;
constexpr uint32_t kSysTickReload = 0xE000E014;
constexpr uint32_t kSysTickValue = 0xE000E018;
constexpr uint32_t kNvicEnable0 = 0xE000E100;
constexpr uint32_t kUart0Irq = 5;

constexpr uint32_t kClockHz = 12000000;  // the internal oscillator, which the chip runs on after reset
constexpr uint32_t kBaud = 19200;

void SetUp() {
  // UART0 on PA0 and PA1: 19200 baud, 8 data bits, even parity, 1 stop bit, as Modbus RTU asks for by default
  Register(kSysctlRcgc1) = Register(kSysctlRcgc1) | 1U;
  Register(kSysctlRcgc2) = Register(kSysctlRcgc2) | 1U;
  Register(kGpioAAfsel) = Register(kGpioAAfsel) | 0x3U;
  Register(kGpioADen) = Register(kGpioADen) | 0x3U;

  Register(kUartControl) = 0;
  // The divisor is clock / (16 * baud), as an integer part and 64ths
  const uint32_t divisor_64ths = ((kClockHz * 8) / kBaud + 1) / 2;
  Register(kUartIntegerBaud) = divisor_64ths / 64;
  Register(kUartFractionalBaud) = divisor_64ths % 64;
  // 8 bits, parity on and even. No FIFO, so every byte raises the interrupt as it arrives: the time of the last
  // byte is what tells the end of a frame.
  Register(kUartLineControl) = (3U << 5) | (1U << 2) | (1U << 1);
  Register(kUartInterruptMask) = kUartInterruptRx;
  Register(kUartControl) = (1U << 9) | (1U << 8) | 1U;  // receiver, transmitter, UART
  Register(kNvicEnable0) = 1U << kUart0Irq;

  // SysTick: an interrupt every millisecond, counted from the processor's clock
  Register(kSysTickReload) = kClockHz / 1000 - 1;
  Register(kSysTickValue) = 0;
  Register(kSysTickControl) = (1U << 2) | (1U << 1) | 1U;
}

}  // namespace

void BoardUartWrite(const uint8_t *data, size_t size) {
  // Waits for room, which is good enough for a reply of a few bytes. On an RS-485 line, switch the driver to transmit
  // here and back to receive when the last byte has left the shift register. A device with more to do in its main
  // loop would send from the transmit interrupt.
  for (size_t i = 0; i < size; ++i) {
    while ((Register(kUartFlags) & kUartFlagTxFull) != 0) {
    }
    Register(kUartData) = data[i];
  }
}

extern "C" {

void Uart0Handler() {
  // Acknowledge before reading, never after: a byte that arrives while this runs then raises the interrupt again,
  // where an acknowledgement at the end would wipe it out and leave the byte waiting until the next one comes.
  Register(kUartInterruptClear) = kUartInterruptRx;
  while ((Register(kUartFlags) & kUartFlagRxEmpty) == 0) {
    const uint32_t data = Register(kUartData);
    if ((data & 0xF00U) == 0) {  // not a byte with a framing, parity, break or overrun error
      OnUartByte(static_cast<uint8_t>(data));
    }
  }
}

void SysTickHandler() {
  OnTick();
}

int main() {
  SetUp();
  for (;;) {
    ModbusPoll();
    // Sleep until the next interrupt: a received byte or the tick. Nothing is polled in between.
    __asm volatile("wfi");
  }
}

}  // extern "C"
