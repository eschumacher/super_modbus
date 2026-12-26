#pragma once

// Internal: the order of events when the transport itself switches an RS-485 transceiver with the RTS line.

#include <cstdint>
#include "super_modbus/transports/serial_transport.hpp"

namespace supermb::detail {

/**
 * @brief Switch to sending, write `data`, wait until it has left the port, and switch back to receiving.
 *
 * The line goes back to receiving whatever happens: a transceiver left in the sending state silences every other
 * device on the bus.
 *
 * @tparam Line Has `bool SetRts(bool high)`, `void Wait(uint32_t ms)`, `int Write(core::ByteView)` (bytes written,
 *         or negative) and `bool Drain()` (true once everything written has been transmitted)
 * @return data.size(), or negative if any step failed
 */
template <typename Line>
int SendWithDirection(Line &line, core::ByteView data, const Rs485Settings &settings) {
  if (!line.SetRts(settings.rts_high_to_send)) {
    return -1;
  }
  if (settings.delay_before_send_ms != 0) {
    line.Wait(settings.delay_before_send_ms);
  }
  const int written = line.Write(data);
  const bool sent = written == static_cast<int>(data.size()) && line.Drain();
  if (sent && settings.delay_after_send_ms != 0) {
    line.Wait(settings.delay_after_send_ms);
  }
  const bool receiving = line.SetRts(!settings.rts_high_to_send);
  return sent && receiving ? written : -1;
}

}  // namespace supermb::detail
