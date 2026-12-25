#pragma once

/**
 * @file super_modbus.hpp
 * @brief Everything: the blocking master and slave classes for RTU, ASCII and TCP, and the portable core.
 *
 * For the core alone (C++11, no I/O), include core/core.hpp instead.
 */

#include "ascii/ascii_frame.hpp"
#include "ascii/ascii_master.hpp"
#include "ascii/ascii_slave.hpp"
#include "common/register_bank.hpp"
#include "core/core.hpp"
#include "rtu/rtu_frame.hpp"
#include "rtu/rtu_master.hpp"
#include "rtu/rtu_slave.hpp"
#include "tcp/tcp_frame.hpp"
#include "tcp/tcp_master.hpp"
#include "tcp/tcp_slave.hpp"
#include "transport/memory_transport.hpp"
