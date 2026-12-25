#pragma once

#include <stdint.h>

namespace supermb {
namespace core {

/** @brief Outcome of a client operation. */
enum class Status : uint8_t {
  kOk,
  kPending,           /**< No complete response yet; keep feeding bytes */
  kInvalidArgument,   /**< Request violates a protocol limit (e.g. quantity) or does not fit */
  kTimeout,           /**< No valid response in time (bad checksums are discarded, so they end here too) */
  kFramingError,      /**< Byte stream is not Modbus; a TCP connection should be closed */
  kMalformedResponse, /**< Well-framed response whose contents do not match the request */
  kException,         /**< Device replied with a Modbus exception */
  kTransportError,    /**< Transport reported a read or write failure */
  kBusy               /**< Too many requests are outstanding to start another */
};

}  // namespace core
}  // namespace supermb
