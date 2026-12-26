#pragma once

#include "../common/master_base.hpp"

namespace supermb {

/**
 * @brief Modbus RTU master (client): binary frames with a CRC, for serial lines.
 *
 * The operations are those of MasterBase: `master.ReadHoldingRegisters(unit_id, address, count)` and so on.
 */
using RtuMaster = BasicMaster<core::RtuFraming>;

}  // namespace supermb
