/**
 * @file example_bare_metal.cpp
 * @brief A Modbus RTU server the way it is written for a microcontroller: interrupts, a tick counter, a main loop
 *
 * Uses only the portable core: C++11, no heap, no exceptions, no operating system. Everything between the two rulers
 * is what goes on the microcontroller; you supply the three things marked "board". Below the second ruler, a small
 * simulation plays the part of the hardware so that the example also runs on a PC:
 *
 *   ./example_bare_metal
 *
 * examples/platforms/cortex-m is the same code on a microcontroller: it builds this file without the simulation,
 * adds the board's side, and runs the firmware on a Cortex-M3 in QEMU.
 *
 * How the pieces fit:
 *
 *   UART receive interrupt  ->  ring buffer  ->  main loop  ->  ServerSession::Process()  ->  UART transmit
 *   1 ms timer interrupt    ->  tick counter ->  main loop  ->  ServerSession::NotifyIdle() when the line is quiet
 *
 * The interrupt handlers only store a byte and a time. The protocol runs in the main loop.
 */

#include <stddef.h>
#include <stdint.h>
#include "super_modbus/core/core.hpp"

// =====================================================================================================================
// On the microcontroller
// =====================================================================================================================

// --- board: send bytes out of the UART (and switch an RS-485 driver to transmit while doing so) ---
void BoardUartWrite(const uint8_t *data, size_t size);

namespace {

using supermb::ExceptionCode;
using namespace supermb::core;  // NOLINT(google-build-using-namespace)

// --- The device's data: here a few registers in RAM ------------------------------------------------------------------

class Device final : public DataModel {
 public:
  Device()
      : holding_(),
        led_(false) {}

  ExceptionCode ReadHoldingRegisters(uint16_t address, MutableRegisterView out) override {
    if (address + out.size() > kHoldingCount) {
      return ExceptionCode::kIllegalDataAddress;
    }
    for (size_t i = 0; i < out.size(); ++i) {
      out.Set(i, holding_[address + i]);
    }
    return ExceptionCode::kNone;
  }
  ExceptionCode WriteHoldingRegisters(uint16_t address, RegisterView values) override {
    if (address + values.size() > kHoldingCount) {
      return ExceptionCode::kIllegalDataAddress;
    }
    for (size_t i = 0; i < values.size(); ++i) {
      holding_[address + i] = values[i];
    }
    return ExceptionCode::kNone;
  }
  ExceptionCode ReadCoils(uint16_t address, MutableBitView out) override {
    if (address != 0 || out.size() != 1) {
      return ExceptionCode::kIllegalDataAddress;
    }
    out.Set(0, led_);
    return ExceptionCode::kNone;
  }
  ExceptionCode WriteCoils(uint16_t address, BitView values) override {
    if (address != 0 || values.size() != 1) {
      return ExceptionCode::kIllegalDataAddress;
    }
    led_ = values[0];  // on a board: write the GPIO pin here
    return ExceptionCode::kNone;
  }

  bool led() const { return led_; }

 private:
  static constexpr size_t kHoldingCount = 16;
  uint16_t holding_[kHoldingCount];
  bool led_;
};

// --- Shared between the interrupt handlers and the main loop ---------------------------------------------------------
//
// One writer (the interrupt) and one reader (the main loop) per variable, each a single machine word or smaller, so no
// locking is needed on the usual 32-bit microcontrollers. On an 8-bit one, read g_ticks_ms and g_last_rx_ms with
// interrupts disabled.

constexpr size_t kRingSize = 256;  // a power of two, and at least one full frame
volatile uint8_t g_ring[kRingSize];
volatile uint16_t g_ring_head = 0;  // written by the receive interrupt
volatile uint16_t g_ring_tail = 0;  // written by the main loop
volatile uint32_t g_ticks_ms = 0;
volatile uint32_t g_last_rx_ms = 0;

// A frame ends when the line has been quiet for 3.5 character times: 4 ms at 9600 baud, and the specification says to
// use a fixed 1.75 ms above 19200 baud. A 1 ms tick cannot measure that, so wait two ticks or more.
constexpr uint32_t kSilenceMs = 5;
constexpr uint8_t kUnitId = 1;

Device g_device;
ServerSession<RtuFraming> g_session(g_device, kUnitId);
bool g_line_was_busy = false;

}  // namespace

// --- board: call from the UART receive interrupt with each byte ---
void OnUartByte(uint8_t byte) {
  const uint16_t head = g_ring_head;
  g_ring[head] = byte;
  g_ring_head = static_cast<uint16_t>((head + 1) % kRingSize);  // if the main loop falls behind, old bytes are lost
  g_last_rx_ms = g_ticks_ms;
}

// --- board: call from a timer interrupt every millisecond ---
void OnTick() {
  g_ticks_ms = g_ticks_ms + 1;
}

/** @brief One pass of the main loop: call it forever, between the other things the device does. */
void ModbusPoll() {
  uint8_t reply[RtuFraming::kMaxAduSize];

  // Take what the interrupt has stored. The ring may wrap, so there can be two stretches of bytes.
  uint8_t received[64];
  size_t count = 0;
  while (g_ring_tail != g_ring_head && count < sizeof(received)) {
    received[count++] = g_ring[g_ring_tail];
    g_ring_tail = static_cast<uint16_t>((g_ring_tail + 1) % kRingSize);
  }
  if (count > 0) {
    g_line_was_busy = true;
    ByteView in(received, count);
    while (const size_t size = g_session.Process(in, reply)) {
      BoardUartWrite(reply, size);
    }
    return;
  }

  // Nothing new. Once the line has been quiet long enough, tell the session: a frame that was damaged on the wire is
  // then dropped instead of swallowing the start of the next one, and a good frame hidden behind noise is served.
  if (g_line_was_busy && g_ticks_ms - g_last_rx_ms >= kSilenceMs) {
    g_line_was_busy = false;
    while (const size_t size = g_session.NotifyIdle(reply)) {
      BoardUartWrite(reply, size);
    }
  }
}

// =====================================================================================================================
// On the PC: a simulation of the board, a master and the wire between them
// =====================================================================================================================

// A real board leaves this half out: examples/platforms/cortex-m builds this file with the macro defined, adds the
// board's three pieces, and runs the result on a Cortex-M3.
#ifndef SUPER_MODBUS_EXAMPLE_ON_TARGET

#include <stdio.h>

namespace {

uint8_t g_sent[RtuFraming::kMaxAduSize];
size_t g_sent_size = 0;

/** @brief Let `ms` milliseconds pass, running the timer interrupt and the main loop as a board would. */
void Run(uint32_t ms) {
  for (uint32_t i = 0; i < ms; ++i) {
    OnTick();
    ModbusPoll();
  }
}

/** @brief Put a request on the wire, one byte per millisecond, and collect what the device answers. */
size_t Exchange(const uint8_t *pdu, size_t pdu_size, bool corrupt, const char *what) {
  uint8_t frame[RtuFraming::kMaxAduSize];
  const size_t size = RtuFraming::Encode(Adu(kUnitId, 0, ByteView(pdu, pdu_size)), frame);
  if (corrupt) {
    frame[2] ^= 0x40;  // a bit flipped on the wire
  }
  g_sent_size = 0;
  for (size_t i = 0; i < size; ++i) {
    OnUartByte(frame[i]);
    Run(1);
  }
  Run(kSilenceMs + 1);

  printf("%-44s ->", what);
  for (size_t i = 0; i < g_sent_size; ++i) {
    printf(" %02X", static_cast<unsigned>(g_sent[i]));
  }
  printf(g_sent_size == 0 ? " (no reply)\n" : "\n");
  return g_sent_size;
}

}  // namespace

void BoardUartWrite(const uint8_t *data, size_t size) {
  for (size_t i = 0; i < size && g_sent_size < sizeof(g_sent); ++i) {
    g_sent[g_sent_size++] = data[i];
  }
}

int main() {
  const uint8_t write_register[] = {0x06, 0x00, 0x02, 0x12, 0x34};
  const uint8_t read_registers[] = {0x03, 0x00, 0x00, 0x00, 0x04};
  const uint8_t led_on[] = {0x05, 0x00, 0x00, 0xFF, 0x00};
  const uint8_t read_too_far[] = {0x03, 0x00, 0x0E, 0x00, 0x04};

  bool ok = Exchange(write_register, sizeof(write_register), false, "write register 2 = 0x1234") == 8;
  ok = Exchange(read_registers, sizeof(read_registers), false, "read registers 0-3") == 13 && g_sent[7] == 0x12 && ok;
  ok = Exchange(led_on, sizeof(led_on), false, "switch the LED on") == 8 && g_device.led() && ok;
  ok = Exchange(read_too_far, sizeof(read_too_far), false, "read past the last register (exception 2)") == 5 &&
       g_sent[1] == 0x83 && g_sent[2] == 0x02 && ok;
  // A damaged request is not answered, and thanks to NotifyIdle() the one after it is
  ok = Exchange(read_registers, sizeof(read_registers), true, "a request damaged on the wire") == 0 && ok;
  ok = Exchange(read_registers, sizeof(read_registers), false, "the next request") == 13 && ok;

  printf(ok ? "All exchanges went as expected.\n" : "Something went wrong.\n");
  return ok ? 0 : 1;
}

#endif  // SUPER_MODBUS_EXAMPLE_ON_TARGET
