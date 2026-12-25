#pragma once

#include <stdint.h>  // not <cstdint>: core/ must build without a C++ standard library

namespace supermb {

enum class ExceptionCode : uint8_t {
  kNone = 0x00, /**< No exception: the request succeeded */
  kInvalidExceptionCode = kNone,
  kIllegalFunction = 0x01,
  kIllegalDataAddress = 0x02,
  kIllegalDataValue = 0x03,
  kServerDeviceFailure = 0x04,
  kAcknowledge = 0x05,
  kServerDeviceBusy = 0x06,
  kMemoryParityError = 0x08,
  kGatewayPathUnavailable = 0x0A,
  kGatewayTargetDeviceFailedToRespond = 0x0B
};

}  // namespace supermb
