#pragma once

#include "../common/master_base.hpp"

namespace supermb {

/**
 * @brief Modbus ASCII master (client): frames of hexadecimal text with an LRC, for serial lines.
 *
 * The operations are those of MasterBase: `master.ReadHoldingRegisters(unit_id, address, count)` and so on.
 */
using AsciiMaster = BasicMaster<core::AsciiFraming>;

}  // namespace supermb
