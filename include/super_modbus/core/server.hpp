#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "data_model.hpp"
#include "device_id.hpp"
#include "framing.hpp"
#include "pdu.hpp"
#include "trace.hpp"

namespace supermb {
namespace core {

/**
 * @brief Executes request PDUs against a DataModel. Knows nothing about framing, addressing, I/O or time.
 */
class Server {
 public:
  explicit Server(ByteOrder order = ByteOrder::BigEndian)
      : order_(order),
        event_count_(0),
        message_count_(0),
        log_(),
        log_size_(0),
        log_head_(0) {}

  ByteOrder GetByteOrder() const { return order_; }

  /**
   * @brief Process one request.
   * @param request Request PDU; must not overlap `response`
   * @param response Buffer of at least kMaxPduSize bytes
   * @return Size of the response PDU (possibly an exception), or 0 if the arguments are unusable
   */
  size_t ProcessPdu(DataModel &model, ByteView request, ByteSpan response) {
    if (request.empty() || response.size() < kMaxPduSize) {
      return 0;
    }
    ++message_count_;
    LogEvent(kReceiveEvent);

    const uint8_t function_code = request[0];
    size_t size = 0;
    response[0] = function_code;
    const ExceptionCode result =
        Dispatch(model, function_code, request.Skip(1), ByteSpan(&response[1], kMaxPduSize - 1), size);
    LogEvent(SendEvent(result));
    // Counts successful requests, except those that only query the counter
    if (result == ExceptionCode::kNone && function_code != static_cast<uint8_t>(FunctionCode::kGetComEventCounter) &&
        function_code != static_cast<uint8_t>(FunctionCode::kGetComEventLog)) {
      ++event_count_;
    }
    return result == ExceptionCode::kNone ? size + 1 : BuildException(function_code, result, response);
  }

 private:
  static constexpr size_t kLogCapacity = 64;
  static constexpr uint8_t kReceiveEvent = 0x80;

  // Handlers take the request data and response buffer without the function code, and set `size` to the bytes written.

  ExceptionCode Dispatch(DataModel &model, uint8_t function_code, ByteView in, ByteSpan out, size_t &size) {
    switch (static_cast<FunctionCode>(function_code)) {
      case FunctionCode::kReadCoils:
      case FunctionCode::kReadDI:
        return ReadBits(model, function_code, in, out, size);
      case FunctionCode::kReadHR:
      case FunctionCode::kReadIR:
        return ReadRegisters(model, function_code, in, out, size);
      case FunctionCode::kWriteSingleCoil:
        return WriteSingleCoil(model, in, out, size);
      case FunctionCode::kWriteSingleReg:
        return WriteSingleRegister(model, in, out, size);
      case FunctionCode::kReadExceptionStatus:
        size = 1;
        return model.ReadExceptionStatus(out[0]);
      case FunctionCode::kDiagnostics:
        return Diagnostics(model, in, out, size);
      case FunctionCode::kGetComEventCounter:
        StoreU16(0, order_, &out[0]);  // status: ready
        StoreU16(event_count_, order_, &out[2]);
        size = 4;
        return ExceptionCode::kNone;
      case FunctionCode::kGetComEventLog:
        return ReadEventLog(out, size);
      case FunctionCode::kWriteMultCoils:
        return WriteMultipleCoils(model, in, out, size);
      case FunctionCode::kWriteMultRegs:
        return WriteMultipleRegisters(model, in, out, size);
      case FunctionCode::kReportSlaveID: {
        size_t count = 0;
        const ExceptionCode result = model.ReportServerId(out.Skip(1), count);
        return FinishCounted(result, count, out, size);
      }
      case FunctionCode::kReadFileRecord:
        return ReadFileRecords(model, in, out, size);
      case FunctionCode::kWriteFileRecord:
        return WriteFileRecords(model, in, out, size);
      case FunctionCode::kMaskWriteReg:
        return MaskWriteRegister(model, in, out, size);
      case FunctionCode::kReadWriteMultRegs:
        return ReadWriteRegisters(model, in, out, size);
      case FunctionCode::kReadFIFOQueue:
        return ReadFifo(model, in, out, size);
      case FunctionCode::kEncapsulatedInterface:
        if (!in.empty() && in[0] == kMeiReadDeviceId) {
          return ReadDeviceId(model, in, out, size);
        }
        return FinishRaw(model.HandleCustom(function_code, in, out, size), out, size);
      default:
        return FinishRaw(model.HandleCustom(function_code, in, out, size), out, size);
    }
  }

  // --- Read Device Identification (43/14) ---

  /** @brief The object after `object_id` in the order of a stream: 0 to 6, then 0x80 to 0xFF. Not for 0xFF. */
  static uint8_t NextDeviceIdObject(uint8_t object_id) {
    return object_id == device_id::kUserApplicationName ? device_id::kFirstPrivate
                                                        : static_cast<uint8_t>(object_id + 1);
  }

  /**
   * @brief Ask the model for an object.
   * @return true if it has it. If not, `error` says whether that is all (kNone) or the request has failed.
   */
  static bool DeviceIdObject(DataModel &model, uint8_t object_id, ByteView &value, ExceptionCode &error) {
    value = ByteView();
    const ExceptionCode result =
        IsDeviceIdObject(object_id) ? model.ReadDeviceIdObject(object_id, value) : ExceptionCode::kIllegalDataAddress;
    error = ExceptionCode::kNone;
    if (result == ExceptionCode::kNone) {
      if (value.size() <= kMaxDeviceIdObjectSize) {
        return true;
      }
      error = ExceptionCode::kServerDeviceFailure;  // would never fit in a response
    } else if (result != ExceptionCode::kIllegalDataAddress) {
      error = result;
    }
    return false;
  }

  /** @brief Whether the model has any object from `first` to `last`. */
  static bool HasDeviceIdObjects(DataModel &model, uint8_t first, uint8_t last, ExceptionCode &error) {
    ByteView value;
    for (unsigned id = first; id <= last; ++id) {
      if (DeviceIdObject(model, static_cast<uint8_t>(id), value, error) || error != ExceptionCode::kNone) {
        return error == ExceptionCode::kNone;
      }
    }
    return false;
  }

  static ExceptionCode ReadDeviceId(DataModel &model, ByteView in, ByteSpan out, size_t &size) {
    if (in.size() != 3 || in[1] < 1 || in[1] > 4) {
      return ExceptionCode::kIllegalDataValue;
    }
    const DeviceIdCode code = static_cast<DeviceIdCode>(in[1]);
    const uint8_t asked = in[2];
    ExceptionCode error = ExceptionCode::kNone;
    ByteView value;

    // A device with no identification at all answers "illegal function", through the model's default
    const bool has_asked = DeviceIdObject(model, asked, value, error);
    if (error != ExceptionCode::kNone) {
      return error;
    }
    if (code == DeviceIdCode::kIndividual && !has_asked) {
      return ExceptionCode::kIllegalDataAddress;
    }

    // What the device has decides its conformity level, whatever was asked for
    uint8_t level = 1;
    if (HasDeviceIdObjects(model, device_id::kFirstPrivate, 0xFF, error)) {
      level = 3;
    } else if (error == ExceptionCode::kNone &&
               HasDeviceIdObjects(model, device_id::kVendorUrl, device_id::kUserApplicationName, error)) {
      level = 2;
    }
    if (error != ExceptionCode::kNone) {
      return error;
    }

    const uint8_t last = code == DeviceIdCode::kBasic      ? device_id::kMajorMinorRevision
                         : code == DeviceIdCode::kRegular  ? device_id::kUserApplicationName
                         : code == DeviceIdCode::kExtended ? uint8_t{0xFF}
                                                           : asked;
    // A stream starts at the object asked for, or at the beginning if the device has no such object in the category
    uint8_t id = has_asked && asked <= last ? asked : uint8_t{0};

    out[0] = kMeiReadDeviceId;
    out[1] = in[1];
    out[2] = static_cast<uint8_t>(0x80 | level);  // 0x80: objects can also be asked for one by one
    out[3] = 0x00;                                // more follows
    out[4] = 0x00;                                // next object
    out[5] = 0;                                   // number of objects
    size = 6;
    for (;;) {
      if (DeviceIdObject(model, id, value, error)) {
        if (size + 2 + value.size() > out.size()) {
          out[3] = 0xFF;
          out[4] = id;
          break;
        }
        out[size] = id;
        out[size + 1] = static_cast<uint8_t>(value.size());
        if (!value.empty()) {
          memcpy(&out[size + 2], value.data(), value.size());
        }
        size += 2 + value.size();
        ++out[5];
      } else if (error != ExceptionCode::kNone) {
        return error;
      }
      if (id >= last) {
        break;
      }
      id = NextDeviceIdObject(id);
    }
    return ExceptionCode::kNone;
  }

  /** @brief A model that reports more bytes than it was given room for must not make us send past the buffer. */
  static ExceptionCode FinishRaw(ExceptionCode result, ByteSpan out, const size_t &size) {
    return result == ExceptionCode::kNone && size > out.size() ? ExceptionCode::kServerDeviceFailure : result;
  }

  static ExceptionCode FinishCounted(ExceptionCode result, size_t count, ByteSpan out, size_t &size) {
    if (result == ExceptionCode::kNone && count > out.size() - 1) {
      return ExceptionCode::kServerDeviceFailure;
    }
    out[0] = static_cast<uint8_t>(count);
    size = count + 1;
    return result;
  }

  static ExceptionCode CheckRange(uint16_t address, uint16_t count, uint16_t max_count) {
    if (count == 0 || count > max_count) {
      return ExceptionCode::kIllegalDataValue;
    }
    return static_cast<uint32_t>(address) + count > 0x10000UL ? ExceptionCode::kIllegalDataAddress
                                                              : ExceptionCode::kNone;
  }

  uint16_t U16(ByteView in, size_t offset) const { return LoadU16(&in[offset], order_); }

  ExceptionCode ReadBits(DataModel &model, uint8_t function_code, ByteView in, ByteSpan out, size_t &size) const {
    if (in.size() < 4) {
      return ExceptionCode::kIllegalDataValue;
    }
    const uint16_t address = U16(in, 0);
    const uint16_t count = U16(in, 2);
    const ExceptionCode range = CheckRange(address, count, kMaxReadBits);
    if (range != ExceptionCode::kNone) {
      return range;
    }
    const size_t bytes = (static_cast<size_t>(count) + 7) / 8;
    memset(&out[1], 0, bytes);
    const MutableBitView bits(&out[1], count);
    const ExceptionCode result = function_code == static_cast<uint8_t>(FunctionCode::kReadCoils)
                                     ? model.ReadCoils(address, bits)
                                     : model.ReadDiscreteInputs(address, bits);
    return FinishCounted(result, bytes, out, size);
  }

  ExceptionCode ReadRegisters(DataModel &model, uint8_t function_code, ByteView in, ByteSpan out, size_t &size) const {
    if (in.size() < 4) {
      return ExceptionCode::kIllegalDataValue;
    }
    const uint16_t address = U16(in, 0);
    const uint16_t count = U16(in, 2);
    const ExceptionCode range = CheckRange(address, count, kMaxReadRegisters);
    if (range != ExceptionCode::kNone) {
      return range;
    }
    const MutableRegisterView registers = PrepareRegisters(&out[1], count);
    const ExceptionCode result = function_code == static_cast<uint8_t>(FunctionCode::kReadHR)
                                     ? model.ReadHoldingRegisters(address, registers)
                                     : model.ReadInputRegisters(address, registers);
    return FinishCounted(result, static_cast<size_t>(count) * 2, out, size);
  }

  /** @brief Zeroed so that a model which forgets a register cannot leak old buffer contents. */
  MutableRegisterView PrepareRegisters(uint8_t *bytes, uint16_t count) const {
    memset(bytes, 0, static_cast<size_t>(count) * 2);
    return MutableRegisterView(bytes, count, order_);
  }

  static ExceptionCode Echo(ExceptionCode result, ByteView in, size_t count, ByteSpan out, size_t &size) {
    memcpy(out.data(), in.data(), count);
    size = count;
    return result;
  }

  ExceptionCode WriteSingleCoil(DataModel &model, ByteView in, ByteSpan out, size_t &size) const {
    if (in.size() < 4) {
      return ExceptionCode::kIllegalDataValue;
    }
    const uint16_t value = U16(in, 2);
    if (value != 0 && value != kCoilOnValue) {
      return ExceptionCode::kIllegalDataValue;
    }
    const uint8_t bit = value == kCoilOnValue ? 1 : 0;
    return Echo(model.WriteCoils(U16(in, 0), BitView(&bit, 1)), in, 4, out, size);
  }

  ExceptionCode WriteSingleRegister(DataModel &model, ByteView in, ByteSpan out, size_t &size) const {
    if (in.size() < 4) {
      return ExceptionCode::kIllegalDataValue;
    }
    return Echo(model.WriteHoldingRegisters(U16(in, 0), RegisterView(&in[2], 1, order_)), in, 4, out, size);
  }

  ExceptionCode WriteMultipleCoils(DataModel &model, ByteView in, ByteSpan out, size_t &size) const {
    if (in.size() < 5) {
      return ExceptionCode::kIllegalDataValue;
    }
    const uint16_t address = U16(in, 0);
    const uint16_t count = U16(in, 2);
    const ExceptionCode range = CheckRange(address, count, kMaxWriteBits);
    if (range != ExceptionCode::kNone) {
      return range;
    }
    const size_t bytes = (static_cast<size_t>(count) + 7) / 8;
    if (in[4] != bytes || in.size() < 5 + bytes) {
      return ExceptionCode::kIllegalDataValue;
    }
    return Echo(model.WriteCoils(address, BitView(&in[5], count)), in, 4, out, size);
  }

  ExceptionCode WriteMultipleRegisters(DataModel &model, ByteView in, ByteSpan out, size_t &size) const {
    if (in.size() < 5) {
      return ExceptionCode::kIllegalDataValue;
    }
    const uint16_t address = U16(in, 0);
    const uint16_t count = U16(in, 2);
    const ExceptionCode range = CheckRange(address, count, kMaxWriteRegisters);
    if (range != ExceptionCode::kNone) {
      return range;
    }
    const size_t bytes = static_cast<size_t>(count) * 2;
    if (in[4] != bytes || in.size() < 5 + bytes) {
      return ExceptionCode::kIllegalDataValue;
    }
    return Echo(model.WriteHoldingRegisters(address, RegisterView(&in[5], count, order_)), in, 4, out, size);
  }

  ExceptionCode MaskWriteRegister(DataModel &model, ByteView in, ByteSpan out, size_t &size) const {
    if (in.size() < 6) {
      return ExceptionCode::kIllegalDataValue;
    }
    const uint16_t address = U16(in, 0);
    const uint16_t and_mask = U16(in, 2);
    const uint16_t or_mask = U16(in, 4);
    uint8_t bytes[2] = {0, 0};
    const ExceptionCode read = model.ReadHoldingRegisters(address, MutableRegisterView(bytes, 1, order_));
    if (read != ExceptionCode::kNone) {
      return read;
    }
    const uint16_t current = LoadU16(bytes, order_);
    StoreU16(static_cast<uint16_t>((current & and_mask) | (or_mask & ~and_mask)), order_, bytes);
    return Echo(model.WriteHoldingRegisters(address, RegisterView(bytes, 1, order_)), in, 6, out, size);
  }

  ExceptionCode ReadWriteRegisters(DataModel &model, ByteView in, ByteSpan out, size_t &size) const {
    if (in.size() < 9) {
      return ExceptionCode::kIllegalDataValue;
    }
    const uint16_t read_address = U16(in, 0);
    const uint16_t read_count = U16(in, 2);
    const uint16_t write_address = U16(in, 4);
    const uint16_t write_count = U16(in, 6);
    const size_t write_bytes = static_cast<size_t>(write_count) * 2;
    ExceptionCode result = CheckRange(read_address, read_count, kMaxReadRegisters);
    if (result == ExceptionCode::kNone) {
      result = CheckRange(write_address, write_count, kMaxReadWriteWriteRegisters);
    }
    if (result != ExceptionCode::kNone) {
      return result;
    }
    if (in[8] != write_bytes || in.size() < 9 + write_bytes) {
      return ExceptionCode::kIllegalDataValue;
    }
    // The specification requires the write to happen before the read
    result = model.WriteHoldingRegisters(write_address, RegisterView(&in[9], write_count, order_));
    if (result != ExceptionCode::kNone) {
      return result;
    }
    result = model.ReadHoldingRegisters(read_address, PrepareRegisters(&out[1], read_count));
    return FinishCounted(result, static_cast<size_t>(read_count) * 2, out, size);
  }

  ExceptionCode ReadFifo(DataModel &model, ByteView in, ByteSpan out, size_t &size) const {
    if (in.size() < 2) {
      return ExceptionCode::kIllegalDataValue;
    }
    uint16_t count = 0;
    const ExceptionCode result = model.ReadFifo(U16(in, 0), PrepareRegisters(&out[4], kMaxFifoRegisters), count);
    if (result != ExceptionCode::kNone) {
      return result;
    }
    if (count > kMaxFifoRegisters) {
      return ExceptionCode::kIllegalDataValue;  // mandated by the specification for an over-full queue
    }
    const uint16_t bytes = static_cast<uint16_t>(2 + count * 2);  // counts the FIFO count field too
    StoreU16(bytes, order_, &out[0]);
    StoreU16(count, order_, &out[2]);
    size = static_cast<size_t>(bytes) + 2;
    return ExceptionCode::kNone;
  }

  ExceptionCode ReadFileRecords(DataModel &model, ByteView in, ByteSpan out, size_t &size) const {
    // Sub-request: reference type (1), file (2), record (2), length in registers (2)
    if (in.empty() || in[0] < 7 || in[0] > kMaxFileReadRequestByteCount || in[0] % 7 != 0 || in.size() < 1U + in[0]) {
      return ExceptionCode::kIllegalDataValue;
    }
    // Sub-response: length in bytes including the reference type (1), reference type (1), data
    size_t used = 0;
    for (size_t offset = 1; offset < 1U + in[0]; offset += 7) {
      const uint16_t count = U16(in, offset + 5);
      const size_t bytes = static_cast<size_t>(count) * 2;
      if (in[offset] != kFileRecordReferenceType || count > kMaxReadRegisters ||
          used + 2 + bytes > kMaxFileRecordByteCount) {
        return ExceptionCode::kIllegalDataValue;
      }
      uint8_t *const record = &out[1 + used];
      record[0] = static_cast<uint8_t>(bytes + 1);
      record[1] = kFileRecordReferenceType;
      const ExceptionCode result =
          model.ReadFileRecord(U16(in, offset + 1), U16(in, offset + 3), PrepareRegisters(record + 2, count));
      if (result != ExceptionCode::kNone) {
        return result;
      }
      used += 2 + bytes;
    }
    return FinishCounted(ExceptionCode::kNone, used, out, size);
  }

  ExceptionCode WriteFileRecords(DataModel &model, ByteView in, ByteSpan out, size_t &size) const {
    if (in.empty() || in[0] < 7 || in[0] > kMaxFileWriteByteCount || in.size() < 1U + in[0]) {
      return ExceptionCode::kIllegalDataValue;
    }
    const size_t end = 1U + in[0];
    // First pass validates the layout so a malformed request changes nothing; second pass applies it
    for (int apply = 0; apply < 2; ++apply) {
      size_t offset = 1;
      while (offset < end) {
        if (offset + 7 > end || in[offset] != kFileRecordReferenceType) {
          return ExceptionCode::kIllegalDataValue;
        }
        const uint16_t count = U16(in, offset + 5);
        const size_t bytes = static_cast<size_t>(count) * 2;
        if (count > kMaxFileWriteByteCount || offset + 7 + bytes > end) {
          return ExceptionCode::kIllegalDataValue;
        }
        if (apply != 0) {
          const RegisterView values(in.data() + offset + 7, count, order_);
          const ExceptionCode result = model.WriteFileRecord(U16(in, offset + 1), U16(in, offset + 3), values);
          if (result != ExceptionCode::kNone) {
            return result;
          }
        }
        offset += 7 + bytes;
      }
    }
    return Echo(ExceptionCode::kNone, in, end, out, size);
  }

  ExceptionCode Diagnostics(DataModel &model, ByteView in, ByteSpan out, size_t &size) const {
    if (in.size() < 2 || in.size() > out.size()) {
      return ExceptionCode::kIllegalDataValue;
    }
    const uint16_t sub_function = U16(in, 0);
    if (sub_function == 0) {
      return Echo(ExceptionCode::kNone, in, in.size(), out, size);
    }
    memcpy(out.data(), in.data(), 2);
    size_t count = 0;
    const ExceptionCode result = model.Diagnostics(sub_function, in.Skip(2), out.Skip(2), count);
    size = count + 2;
    return FinishRaw(result, out, size);
  }

  void LogEvent(uint8_t event) {
    log_[log_head_] = event;
    log_head_ = static_cast<uint8_t>((log_head_ + 1) % kLogCapacity);
    if (log_size_ < kLogCapacity) {
      ++log_size_;
    }
  }

  static uint8_t SendEvent(ExceptionCode result) {
    switch (result) {
      case ExceptionCode::kNone:
        return 0x40;
      case ExceptionCode::kIllegalFunction:
      case ExceptionCode::kIllegalDataAddress:
      case ExceptionCode::kIllegalDataValue:
        return 0x41;
      case ExceptionCode::kServerDeviceFailure:
        return 0x42;
      case ExceptionCode::kAcknowledge:
      case ExceptionCode::kServerDeviceBusy:
        return 0x44;
      default:
        return 0x40;
    }
  }

  ExceptionCode ReadEventLog(ByteSpan out, size_t &size) const {
    StoreU16(0, order_, &out[1]);  // status: ready
    StoreU16(event_count_, order_, &out[3]);
    StoreU16(message_count_, order_, &out[5]);
    for (size_t i = 0; i < log_size_; ++i) {  // most recent first
      out[7 + i] = log_[(log_head_ + kLogCapacity - 1 - i) % kLogCapacity];
    }
    return FinishCounted(ExceptionCode::kNone, 6U + log_size_, out, size);
  }

  ByteOrder order_;
  uint16_t event_count_;
  uint16_t message_count_;
  uint8_t log_[kLogCapacity];
  uint8_t log_size_;
  uint8_t log_head_;
};

/** @brief What became of a frame offered to a server. */
enum class ServeResult : uint8_t {
  kIgnored, /**< Addressed to another unit, or a serial broadcast that is not a write */
  kNoReply, /**< Serial broadcast write: executed, nothing to send */
  kReply    /**< Executed, and a reply was written */
};

/** @brief Unit id that, like 0, addresses "the device at the other end of this connection" over TCP and UDP. */
constexpr uint8_t kMbapDirectUnitId = 0xFF;

/**
 * @brief Address-filter one frame, execute it, and encode the reply into `out` (at least Framing::kMaxAduSize).
 *
 * On serial lines, unit 0 is a broadcast: writes are executed and nothing is answered. Over TCP and UDP there is no
 * broadcast, and units 0 and 255 mean this device, whatever its own id.
 *
 * @param accept_any_unit Answer every unit id (TCP and UDP only), as devices with a single data model commonly do
 * @param counters If given, what became of the frame is counted there (all but `bad_frames`, which a decoder counts)
 */
template <typename Framing>
ServeResult ServeAdu(Server &server, DataModel &model, uint8_t unit_id, const Adu &request, ByteSpan out,
                     size_t &reply_size, bool accept_any_unit = false, ServerCounters *counters = nullptr) {
  ServerCounters unused = ServerCounters();
  ServerCounters &count = counters != nullptr ? *counters : unused;
  reply_size = 0;
  const bool direct = Framing::kHasTransactionId;
  const bool broadcast = !direct && request.unit_id == 0;
  const bool addressed = request.unit_id == unit_id ||
                         (direct && (accept_any_unit || request.unit_id == 0 || request.unit_id == kMbapDirectUnitId));
  if (broadcast ? !IsBroadcastableWrite(static_cast<FunctionCode>(request.pdu[0])) : !addressed) {
    ++count.ignored;
    return ServeResult::kIgnored;
  }
  const ByteSpan pdu = out.Skip(Framing::kPduOffset);
  const size_t pdu_size = server.ProcessPdu(model, request.pdu, pdu);
  ++count.requests;
  // Read before the PDU is framed, which ASCII does in place
  count.exceptions += pdu_size > 0 && (pdu[0] & kExceptionFunctionCodeMask) != 0 ? 1 : 0;
  if (broadcast) {
    ++count.broadcasts;
    return ServeResult::kNoReply;
  }
  reply_size = Framing::Encode(Adu(request.unit_id, request.transaction_id, pdu.First(pdu_size)), out);
  count.replies += reply_size > 0 ? 1 : 0;
  return reply_size > 0 ? ServeResult::kReply : ServeResult::kIgnored;
}

/**
 * @brief A complete Modbus server for one connection or serial line. You own the I/O:
 *
 *     ServerSession<RtuFraming> session(my_data, 1);
 *     uint8_t reply[RtuFraming::kMaxAduSize];
 *     ByteView in(rx, rx_size);                       // any number of bytes, split anywhere
 *     while (size_t n = session.Process(in, reply)) {
 *       uart_send(reply, n);
 *     }
 *
 * On a serial line, also call NotifyIdle() when nothing has arrived for a few milliseconds, and send its reply the same
 * way: it lets the session recover from a corrupted request before the next one. Use one session per TCP connection;
 * sessions can share a DataModel.
 */
template <typename Framing>
class ServerSession {
 public:
  ServerSession(DataModel &model, uint8_t unit_id, ByteOrder order = ByteOrder::BigEndian)
      : model_(model),
        server_(order),
        decoder_(Direction::kRequest, order),
        unit_id_(unit_id),
        accept_any_unit_(false),
        counters_() {}

  /** @brief TCP and UDP only: answer requests for every unit id, not just this one, 0 and 255. */
  void SetAcceptAnyUnitId(bool accept) { accept_any_unit_ = accept; }

  /**
   * @brief Have `function` told all bytes that Process() is given and every reply it encodes. A null function, the
   *        default, turns tracing off.
   */
  void SetTrace(TraceFunction function, void *context = nullptr) { tracer_.Set(function, context); }

  /** @brief What has been received so far, and what became of it. */
  ServerCounters Counters() const {
    ServerCounters counters = counters_;
    counters.bad_frames = decoder_.Errors();
    return counters;
  }
  void ResetCounters() {
    counters_ = ServerCounters();
    decoder_.ResetErrors();
  }

  /**
   * @brief Consume received bytes up to and including the next request that needs a reply.
   * @param in Received bytes; advanced past what was consumed
   * @param out Reply buffer of at least Framing::kMaxAduSize bytes
   * @return Size of the reply to send, or 0 once `in` is used up
   */
  size_t Process(ByteView &in, ByteSpan out) {
    size_t reply_size = 0;
    const ByteView before = in;
    bool found = decoder_.Next(in);
    tracer_.Received(before.First(before.size() - in.size()));
    while (found) {
      ServeAdu<Framing>(server_, model_, unit_id_, decoder_.Frame(), out, reply_size, accept_any_unit_, &counters_);
      if (reply_size != 0) {
        break;
      }
      const ByteView rest = in;
      found = decoder_.Next(in);
      tracer_.Received(rest.First(rest.size() - in.size()));
    }
    tracer_.Sent(ByteView(out.data(), reply_size));
    return reply_size;
  }

  /** @brief Report a silent line (serial) or the end of a datagram (UDP); see the framing's Decoder. */
  size_t NotifyIdle(ByteSpan out) {
    size_t reply_size = 0;
    while (reply_size == 0 && decoder_.NotifyIdle()) {
      ServeAdu<Framing>(server_, model_, unit_id_, decoder_.Frame(), out, reply_size, accept_any_unit_, &counters_);
    }
    tracer_.Sent(ByteView(out.data(), reply_size));
    return reply_size;
  }

  /** @brief The stream is not Modbus: close the connection. */
  bool Failed() const { return decoder_.Failed(); }
  void Reset() { decoder_.Reset(); }

 private:
  DataModel &model_;
  Server server_;
  typename Framing::Decoder decoder_;
  uint8_t unit_id_;
  bool accept_any_unit_;
  ServerCounters counters_;
  Tracer tracer_;
};

}  // namespace core
}  // namespace supermb
