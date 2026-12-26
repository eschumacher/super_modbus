#pragma once

/**
 * @file super_modbus.hpp
 * @brief The blocking masters and slaves for RTU, ASCII and TCP (C++17), and the portable core they are built on.
 *
 * The library has three layers; include the one you need:
 *
 *     super_modbus/core/core.hpp     the core alone: all of Modbus without I/O, header-only C++11
 *     super_modbus/super_modbus.hpp  this: masters and slaves over any ByteTransport, yours included
 *     super_modbus/transports.hpp    all of it: TCP, UDP and serial ports and a TCP server, for Linux, macOS, Windows
 *
 * The CMake targets are named alike: core, super-modbus and transports, each with `super-modbus::` in front.
 */

#include "blocking/byte_transport.hpp"
#include "blocking/master.hpp"
#include "blocking/memory_transport.hpp"
#include "blocking/register_bank.hpp"
#include "blocking/result.hpp"
#include "blocking/slave.hpp"
#include "blocking/trace_printer.hpp"
#include "core/core.hpp"
