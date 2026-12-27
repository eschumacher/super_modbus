#pragma once

/**
 * @file transports.hpp
 * @brief Everything: the transports for TCP, UDP and serial ports and the TCP and UDP servers, for Linux, macOS, the
 *        BSDs and Windows, together with the masters, the slaves and the core (super_modbus.hpp).
 *
 * Link the CMake target transports (with `super-modbus::` in front), or what pkg-config says for
 * `super-modbus-transports`.
 */

#include "super_modbus.hpp"
#include "transports/serial_transport.hpp"
#include "transports/tcp_server.hpp"
#include "transports/tcp_transport.hpp"
#include "transports/udp_server.hpp"
#include "transports/udp_transport.hpp"
