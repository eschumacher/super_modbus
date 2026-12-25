#pragma once

#include "../common/slave_base.hpp"

namespace supermb {

/**
 * @brief Modbus TCP slave (server), for one connection; over a datagram transport, Modbus UDP.
 *
 * Add the registers and coils it serves (SlaveBase), then call Poll() or ProcessIncomingFrame() with your transport.
 */
using TcpSlave = BasicSlave<core::MbapFraming>;

}  // namespace supermb
