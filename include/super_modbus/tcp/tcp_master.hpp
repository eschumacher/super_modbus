#pragma once

#include "../common/master_base.hpp"

namespace supermb {

/**
 * @brief Modbus TCP master (client); over a datagram transport, Modbus UDP.
 *
 * The operations are those of MasterBase: `master.ReadHoldingRegisters(unit_id, address, count)` and so on.
 */
using TcpMaster = BasicMaster<core::MbapFraming>;

}  // namespace supermb
