#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "framing.hpp"
#include "pdu.hpp"
#include "status.hpp"

namespace supermb {
namespace core {

// ---------------------------------------------------------------------------------------------------------------------
// Request PDUs. Each returns the PDU size, or 0 if the arguments break a protocol limit or do not fit in `out`.
// ---------------------------------------------------------------------------------------------------------------------

/** @brief Requests that are only a function code: 7, 11, 12, 17. */
inline size_t BuildSimpleRequest(FunctionCode function_code, ByteSpan out) {
  if (out.empty()) {
    return 0;
  }
  out[0] = static_cast<uint8_t>(function_code);
  return 1;
}

inline bool IsValidRange(uint16_t address, size_t count, uint16_t max_count) {
  return count > 0 && count <= max_count && static_cast<uint32_t>(address) + count <= 0x10000UL;
}

/** @brief Function codes 1 to 4. */
inline size_t BuildReadRequest(FunctionCode function_code, uint16_t address, uint16_t count, ByteOrder order,
                               ByteSpan out) {
  const bool bits = function_code == FunctionCode::kReadCoils || function_code == FunctionCode::kReadDI;
  if (!IsValidRange(address, count, bits ? kMaxReadBits : kMaxReadRegisters) || out.size() < 5) {
    return 0;
  }
  out[0] = static_cast<uint8_t>(function_code);
  StoreU16(address, order, &out[1]);
  StoreU16(count, order, &out[3]);
  return 5;
}

/** @brief Function codes 3 and 4 for wide registers: `count` values of 32 bits at an address each. */
inline size_t BuildReadWideRequest(FunctionCode function_code, uint16_t address, uint16_t count, ByteOrder order,
                                   ByteSpan out) {
  return count > kMaxReadWideRegisters ? 0 : BuildReadRequest(function_code, address, count, order, out);
}

inline size_t BuildWriteSingleRegister(uint16_t address, uint16_t value, ByteOrder order, ByteSpan out) {
  if (out.size() < 5) {
    return 0;
  }
  out[0] = static_cast<uint8_t>(FunctionCode::kWriteSingleReg);
  StoreU16(address, order, &out[1]);
  StoreU16(value, order, &out[3]);
  return 5;
}

/** @brief Function code 6 for a wide register: four bytes of data, not two. */
inline size_t BuildWriteSingleWideRegister(uint16_t address, uint32_t value, ByteOrder order, WordOrder word_order,
                                           ByteSpan out) {
  if (out.size() < kWriteWideRegisterPduSize) {
    return 0;
  }
  out[0] = static_cast<uint8_t>(FunctionCode::kWriteSingleReg);
  StoreU16(address, order, &out[1]);
  StoreU32(value, order, word_order, &out[3]);
  return kWriteWideRegisterPduSize;
}

inline size_t BuildWriteSingleCoil(uint16_t address, bool value, ByteOrder order, ByteSpan out) {
  const size_t size = BuildWriteSingleRegister(address, value ? kCoilOnValue : uint16_t{0}, order, out);
  if (size > 0) {
    out[0] = static_cast<uint8_t>(FunctionCode::kWriteSingleCoil);
  }
  return size;
}

inline size_t BuildWriteMultipleRegisters(uint16_t address, Span<const uint16_t> values, ByteOrder order,
                                          ByteSpan out) {
  const size_t bytes = values.size() * 2;
  if (!IsValidRange(address, values.size(), kMaxWriteRegisters) || out.size() < 6 + bytes) {
    return 0;
  }
  out[0] = static_cast<uint8_t>(FunctionCode::kWriteMultRegs);
  StoreU16(address, order, &out[1]);
  StoreU16(static_cast<uint16_t>(values.size()), order, &out[3]);
  out[5] = static_cast<uint8_t>(bytes);
  for (size_t i = 0; i < values.size(); ++i) {
    StoreU16(values[i], order, &out[6 + 2 * i]);
  }
  return 6 + bytes;
}

/** @brief Function code 16 for wide registers: the quantity counts values, each of four bytes. */
inline size_t BuildWriteMultipleWideRegisters(uint16_t address, Span<const uint32_t> values, ByteOrder order,
                                              WordOrder word_order, ByteSpan out) {
  const size_t bytes = values.size() * 4;
  if (!IsValidRange(address, values.size(), kMaxWriteWideRegisters) || out.size() < 6 + bytes) {
    return 0;
  }
  out[0] = static_cast<uint8_t>(FunctionCode::kWriteMultRegs);
  StoreU16(address, order, &out[1]);
  StoreU16(static_cast<uint16_t>(values.size()), order, &out[3]);
  out[5] = static_cast<uint8_t>(bytes);
  for (size_t i = 0; i < values.size(); ++i) {
    StoreU32(values[i], order, word_order, &out[6 + 4 * i]);
  }
  return 6 + bytes;
}

inline size_t BuildWriteMultipleCoils(uint16_t address, Span<const bool> values, ByteOrder order, ByteSpan out) {
  const size_t bytes = (values.size() + 7) / 8;
  if (!IsValidRange(address, values.size(), kMaxWriteBits) || out.size() < 6 + bytes) {
    return 0;
  }
  const uint16_t count = static_cast<uint16_t>(values.size());
  out[0] = static_cast<uint8_t>(FunctionCode::kWriteMultCoils);
  StoreU16(address, order, &out[1]);
  StoreU16(count, order, &out[3]);
  out[5] = static_cast<uint8_t>(bytes);
  memset(&out[6], 0, bytes);
  MutableBitView bits(&out[6], count);
  for (size_t i = 0; i < count; ++i) {
    bits.Set(i, values[i]);
  }
  return 6 + bytes;
}

inline size_t BuildMaskWriteRegister(uint16_t address, uint16_t and_mask, uint16_t or_mask, ByteOrder order,
                                     ByteSpan out) {
  if (out.size() < 7) {
    return 0;
  }
  out[0] = static_cast<uint8_t>(FunctionCode::kMaskWriteReg);
  StoreU16(address, order, &out[1]);
  StoreU16(and_mask, order, &out[3]);
  StoreU16(or_mask, order, &out[5]);
  return 7;
}

inline size_t BuildReadWriteRegisters(uint16_t read_address, uint16_t read_count, uint16_t write_address,
                                      Span<const uint16_t> values, ByteOrder order, ByteSpan out) {
  const size_t bytes = values.size() * 2;
  if (!IsValidRange(read_address, read_count, kMaxReadRegisters) ||
      !IsValidRange(write_address, values.size(), kMaxReadWriteWriteRegisters) || out.size() < 10 + bytes) {
    return 0;
  }
  out[0] = static_cast<uint8_t>(FunctionCode::kReadWriteMultRegs);
  StoreU16(read_address, order, &out[1]);
  StoreU16(read_count, order, &out[3]);
  StoreU16(write_address, order, &out[5]);
  StoreU16(static_cast<uint16_t>(values.size()), order, &out[7]);
  out[9] = static_cast<uint8_t>(bytes);
  for (size_t i = 0; i < values.size(); ++i) {
    StoreU16(values[i], order, &out[10 + 2 * i]);
  }
  return 10 + bytes;
}

inline size_t BuildReadFifo(uint16_t address, ByteOrder order, ByteSpan out) {
  if (out.size() < 3) {
    return 0;
  }
  out[0] = static_cast<uint8_t>(FunctionCode::kReadFIFOQueue);
  StoreU16(address, order, &out[1]);
  return 3;
}

inline size_t BuildDiagnostics(uint16_t sub_function, ByteView data, ByteOrder order, ByteSpan out) {
  const size_t size = 3 + data.size();
  if (size > kMaxPduSize || out.size() < size) {
    return 0;
  }
  out[0] = static_cast<uint8_t>(FunctionCode::kDiagnostics);
  StoreU16(sub_function, order, &out[1]);
  if (!data.empty()) {
    memcpy(&out[3], data.data(), data.size());
  }
  return size;
}

/** @brief One record of a file read. */
struct FileRecordRef {
  uint16_t file;
  uint16_t record;
  uint16_t length; /**< In registers */
};

inline size_t BuildReadFileRecords(Span<const FileRecordRef> records, ByteOrder order, ByteSpan out) {
  const size_t bytes = records.size() * 7;
  if (records.empty() || bytes > kMaxFileReadRequestByteCount || out.size() < 2 + bytes) {
    return 0;
  }
  out[0] = static_cast<uint8_t>(FunctionCode::kReadFileRecord);
  out[1] = static_cast<uint8_t>(bytes);
  size_t response_bytes = 0;
  for (size_t i = 0; i < records.size(); ++i) {
    uint8_t *const entry = &out[2 + 7 * i];
    entry[0] = kFileRecordReferenceType;
    StoreU16(records[i].file, order, entry + 1);
    StoreU16(records[i].record, order, entry + 3);
    StoreU16(records[i].length, order, entry + 5);
    if (records[i].length > kMaxReadRegisters) {
      return 0;
    }
    response_bytes += 2 + 2 * static_cast<size_t>(records[i].length);
  }
  return response_bytes <= kMaxFileRecordByteCount ? 2 + bytes : 0;
}

/** @brief Append one record to a file write request. Start with size = 0; returns the new size, or 0 if full. */
inline size_t AppendWriteFileRecord(uint16_t file, uint16_t record, Span<const uint16_t> values, ByteOrder order,
                                    ByteSpan out, size_t size) {
  const size_t start = size == 0 ? 2 : size;
  const size_t end = start + 7 + values.size() * 2;
  if (end > 2U + kMaxFileWriteByteCount || out.size() < end) {
    return 0;
  }
  out[0] = static_cast<uint8_t>(FunctionCode::kWriteFileRecord);
  out[1] = static_cast<uint8_t>(end - 2);
  out[start] = kFileRecordReferenceType;
  StoreU16(file, order, &out[start + 1]);
  StoreU16(record, order, &out[start + 3]);
  StoreU16(static_cast<uint16_t>(values.size()), order, &out[start + 5]);
  for (size_t i = 0; i < values.size(); ++i) {
    StoreU16(values[i], order, &out[start + 7 + 2 * i]);
  }
  return end;
}

// ---------------------------------------------------------------------------------------------------------------------
// Response PDUs. The returned views point into `pdu`, so nothing is copied.
// ---------------------------------------------------------------------------------------------------------------------

/** @brief Response with a one-byte count (1-4, 12, 17, 20, 23): `data` is what follows the count. */
inline Status ParseCounted(ByteView pdu, ByteView &data) {
  if (pdu.size() < 2 || pdu.size() != 2U + pdu[1]) {
    return Status::kMalformedResponse;
  }
  data = pdu.Skip(2);
  return Status::kOk;
}

/** @brief Registers from a response to function code 3, 4 or 23. */
inline Status ParseRegisters(ByteView pdu, uint16_t expected_count, ByteOrder order, RegisterView &registers) {
  ByteView data;
  if (ParseCounted(pdu, data) != Status::kOk || data.size() != static_cast<size_t>(expected_count) * 2) {
    return Status::kMalformedResponse;
  }
  registers = RegisterView(data.data(), expected_count, order);
  return Status::kOk;
}

/** @brief Wide registers from a response to function code 3 or 4: four bytes for each. */
inline Status ParseWideRegisters(ByteView pdu, uint16_t expected_count, ByteOrder order, WideRegisterView &registers) {
  ByteView data;
  if (ParseCounted(pdu, data) != Status::kOk || data.size() != static_cast<size_t>(expected_count) * 4) {
    return Status::kMalformedResponse;
  }
  registers = WideRegisterView(data.data(), expected_count, order);
  return Status::kOk;
}

/** @brief Bits from a response to function code 1 or 2. */
inline Status ParseBits(ByteView pdu, uint16_t expected_count, BitView &bits) {
  ByteView data;
  if (ParseCounted(pdu, data) != Status::kOk || data.size() != (static_cast<size_t>(expected_count) + 7) / 8) {
    return Status::kMalformedResponse;
  }
  bits = BitView(data.data(), expected_count);
  return Status::kOk;
}

/** @brief Whether a request is a write of one wide register, which is longer than one of 16 bits. */
inline bool IsWideWriteRequest(ByteView request) {
  return request.size() == kWriteWideRegisterPduSize &&
         request[0] == static_cast<uint8_t>(FunctionCode::kWriteSingleReg);
}

/** @brief How much of a write request its response repeats: the start (5, 6, 15, 16), or all of it (21, 22, wide 6). */
inline size_t WriteEchoSize(ByteView request) {
  const FunctionCode function_code = static_cast<FunctionCode>(request[0]);
  const bool whole = function_code == FunctionCode::kWriteFileRecord || function_code == FunctionCode::kMaskWriteReg ||
                     IsWideWriteRequest(request);
  return whole ? request.size() : 5;
}

/** @brief Check a write response against the request it has to repeat; see WriteEchoSize(). */
inline Status ParseWriteEcho(ByteView pdu, ByteView request) {
  const size_t size = WriteEchoSize(request);
  return pdu.size() == size && request.size() >= size && memcmp(pdu.data(), request.data(), size) == 0
             ? Status::kOk
             : Status::kMalformedResponse;
}

inline Status ParseFifo(ByteView pdu, ByteOrder order, RegisterView &registers) {
  if (pdu.size() < 5) {
    return Status::kMalformedResponse;
  }
  const uint16_t bytes = LoadU16(&pdu[1], order);
  const uint16_t count = LoadU16(&pdu[3], order);
  if (count > kMaxFifoRegisters || bytes != 2 + count * 2 || pdu.size() != 3U + bytes) {
    return Status::kMalformedResponse;
  }
  registers = RegisterView(pdu.data() + 5, count, order);
  return Status::kOk;
}

/** @brief Status word (0 = ready, 0xFFFF = busy) and event count from a response to function code 11. */
inline Status ParseEventCounter(ByteView pdu, ByteOrder order, uint16_t &status, uint16_t &count) {
  if (pdu.size() != 5) {
    return Status::kMalformedResponse;
  }
  status = LoadU16(&pdu[1], order);
  count = LoadU16(&pdu[3], order);
  return Status::kOk;
}

/**
 * @brief Take the next record from a file read response.
 *
 * Get `data` from ParseCounted(), then call once per requested record, in order: the response does not repeat the file
 * and record numbers.
 */
inline Status NextFileRecord(ByteView &data, uint16_t expected_length, ByteOrder order, RegisterView &registers) {
  const size_t bytes = static_cast<size_t>(expected_length) * 2;
  if (data.size() < 2 + bytes || data[0] != bytes + 1 || data[1] != kFileRecordReferenceType) {
    return Status::kMalformedResponse;
  }
  registers = RegisterView(data.data() + 2, expected_length, order);
  data = data.Skip(2 + bytes);
  return Status::kOk;
}

}  // namespace core
}  // namespace supermb
