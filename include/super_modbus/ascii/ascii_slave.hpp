#pragma once

#include "../common/slave_base.hpp"

namespace supermb {

/**
 * @brief Modbus ASCII slave (server): frames of hexadecimal text with an LRC, for serial lines.
 *
 * Add the registers and coils it serves (SlaveBase), then call Poll() or ProcessIncomingFrame() with your transport.
 */
using AsciiSlave = BasicSlave<core::AsciiFraming>;

}  // namespace supermb
