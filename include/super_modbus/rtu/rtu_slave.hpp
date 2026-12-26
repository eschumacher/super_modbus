#pragma once

#include "../common/slave_base.hpp"

namespace supermb {

/**
 * @brief Modbus RTU slave (server): binary frames with a CRC, for serial lines.
 *
 * Add the registers and coils it serves (SlaveBase), then call Poll() or ProcessIncomingFrame() with your transport.
 */
using RtuSlave = BasicSlave<core::RtuFraming>;

}  // namespace supermb
