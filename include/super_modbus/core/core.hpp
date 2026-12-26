#pragma once

/**
 * @file core.hpp
 * @brief The portable Modbus core: header-only C++11, no heap, exceptions, RTTI, threads, clock or OS calls.
 *
 * Needs only <stddef.h>, <stdint.h> and <string.h>. Nothing here performs I/O: hand it received bytes and it hands back
 * bytes to send, so it fits an interrupt handler, an RTOS task, an event loop or a blocking thread equally well.
 */

#include "client.hpp"
#include "data_model.hpp"
#include "device_id.hpp"
#include "event_client.hpp"
#include "framing.hpp"
#include "pdu.hpp"
#include "server.hpp"
#include "status.hpp"
#include "trace.hpp"
#include "version.hpp"
