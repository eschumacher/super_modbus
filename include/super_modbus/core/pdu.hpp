#pragma once

#include <stddef.h>
#include <stdint.h>
#include "byte_order.hpp"
#include "exception_code.hpp"
#include "function_code.hpp"
#include "span.hpp"
#include "views.hpp"

/**
 * @file pdu.hpp
 * @brief Protocol data unit (function code + data): the part of Modbus that is identical on every transport.
 */

namespace supermb {
namespace core {

constexpr size_t kMaxPduSize = 253;

// Quantity limits from the Modbus Application Protocol specification V1.1b3
constexpr uint16_t kMaxReadBits = 2000;
constexpr uint16_t kMaxWriteBits = 1968;
constexpr uint16_t kMaxReadRegisters = 125;
constexpr uint16_t kMaxWriteRegisters = 123;
constexpr uint16_t kMaxReadWriteWriteRegisters = 121;

// Wide registers (32 bits at each address, as in Enron Modbus) are in no specification: as many as fit in a PDU
constexpr uint16_t kMaxReadWideRegisters = 62;
constexpr uint16_t kMaxWriteWideRegisters = 61;
/** @brief A write of one wide register (function code 6), and its response: function code, address, four bytes. */
constexpr size_t kWriteWideRegisterPduSize = 7;

constexpr uint16_t kMaxFifoRegisters = 31;
constexpr uint8_t kMaxFileRecordByteCount = 245;
constexpr uint8_t kMaxFileReadRequestByteCount = 245;
constexpr uint8_t kMaxFileWriteByteCount = 251;

/** @brief Whether a decoder expects requests (it runs in a server) or responses (it runs in a client). */
enum class Direction : uint8_t { kRequest, kResponse };

/** @brief What the first bytes of a PDU say about its total length. */
struct PduLength {
  enum Kind : uint8_t {
    kNeedMore, /**< Undetermined until at least `size` bytes are present */
    kKnown,    /**< PDU is exactly `size` bytes */
    kUnknown,  /**< Length is not derivable (diagnostics, custom function codes) */
    kInvalid   /**< Cannot be the start of a valid PDU */
  };
  Kind kind;
  size_t size;
};

inline PduLength MakePduLength(size_t size) {
  const PduLength known = {PduLength::kKnown, size};
  const PduLength invalid = {PduLength::kInvalid, 0};
  return size <= kMaxPduSize ? known : invalid;
}

/** @brief Length of a PDU whose byte-count field is at `index`, counting the bytes that follow that field. */
inline PduLength CountedPduLength(ByteView pdu, size_t index) {
  const PduLength need = {PduLength::kNeedMore, index + 1};
  return pdu.size() <= index ? need : MakePduLength(index + 1 + pdu[index]);
}

/** @brief Length of a Read Device Identification response: a header, then objects that each give their own length. */
inline PduLength DeviceIdResponseLength(ByteView pdu) {
  const PduLength invalid = {PduLength::kInvalid, 0};
  size_t position = 7;  // function code, MEI type, code, conformity, more follows, next object, number of objects
  if (pdu.size() < position) {
    const PduLength need_header = {PduLength::kNeedMore, position};
    return need_header;
  }
  for (uint8_t i = 0; i < pdu[6]; ++i) {
    if (pdu.size() < position + 2) {
      const PduLength need_object = {PduLength::kNeedMore, position + 2};
      return need_object;
    }
    position += 2U + pdu[position + 1];
    if (position > kMaxPduSize) {
      return invalid;
    }
  }
  return MakePduLength(position);
}

/** @brief Work out the length of a PDU from its leading bytes. RTU has no length field, so it depends on this. */
inline PduLength DeterminePduLength(Direction direction, ByteView pdu, ByteOrder order) {
  const PduLength need_function_code = {PduLength::kNeedMore, 1};
  const PduLength unknown = {PduLength::kUnknown, 0};
  const PduLength invalid = {PduLength::kInvalid, 0};
  if (pdu.empty()) {
    return need_function_code;
  }
  const bool request = direction == Direction::kRequest;
  if (pdu[0] == 0 || (request && pdu[0] >= kExceptionFunctionCodeMask)) {
    return invalid;
  }
  if (pdu[0] >= kExceptionFunctionCodeMask) {
    return MakePduLength(2);
  }
  switch (static_cast<FunctionCode>(pdu[0])) {
    case FunctionCode::kReadCoils:
    case FunctionCode::kReadDI:
    case FunctionCode::kReadHR:
    case FunctionCode::kReadIR:
      return request ? MakePduLength(5) : CountedPduLength(pdu, 1);
    case FunctionCode::kWriteSingleCoil:
    case FunctionCode::kWriteSingleReg:
      return MakePduLength(5);
    case FunctionCode::kReadExceptionStatus:
      return MakePduLength(request ? 1 : 2);
    case FunctionCode::kGetComEventCounter:
      return MakePduLength(request ? 1 : 5);
    case FunctionCode::kGetComEventLog:
    case FunctionCode::kReportSlaveID:
      return request ? MakePduLength(1) : CountedPduLength(pdu, 1);
    case FunctionCode::kWriteMultCoils:
    case FunctionCode::kWriteMultRegs:
      return request ? CountedPduLength(pdu, 5) : MakePduLength(5);
    case FunctionCode::kReadFileRecord:
    case FunctionCode::kWriteFileRecord:
      return CountedPduLength(pdu, 1);
    case FunctionCode::kMaskWriteReg:
      return MakePduLength(7);
    case FunctionCode::kReadWriteMultRegs:
      return CountedPduLength(pdu, request ? 9 : 1);
    case FunctionCode::kReadFIFOQueue: {
      if (request) {
        return MakePduLength(3);
      }
      const PduLength need_count = {PduLength::kNeedMore, 3};
      return pdu.size() < 3 ? need_count : MakePduLength(3 + static_cast<size_t>(LoadU16(&pdu[1], order)));
    }
    case FunctionCode::kEncapsulatedInterface: {
      const PduLength need_type = {PduLength::kNeedMore, 2};
      if (pdu.size() < 2) {
        return need_type;
      }
      if (pdu[1] != kMeiReadDeviceId) {
        return unknown;
      }
      return request ? MakePduLength(4) : DeviceIdResponseLength(pdu);
    }
    default:
      return unknown;
  }
}

/** @brief Write an exception response PDU; returns its size. `out` must hold two bytes. */
inline size_t BuildException(uint8_t function_code, ExceptionCode code, ByteSpan out) {
  out[0] = static_cast<uint8_t>(function_code | kExceptionFunctionCodeMask);
  out[1] = static_cast<uint8_t>(code);
  return 2;
}

}  // namespace core
}  // namespace supermb
