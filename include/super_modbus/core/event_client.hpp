#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "checksum.hpp"
#include "client.hpp"
#include "device_id.hpp"
#include "framing.hpp"
#include "pdu.hpp"
#include "status.hpp"
#include "trace.hpp"

/**
 * @file event_client.hpp
 * @brief An event-driven Modbus client: it never waits, sleeps, reads a clock or performs I/O.
 *
 * You start requests, hand over the bytes that arrive and the time, and hear about each request's end through a
 * callback or by polling:
 *
 *     Client<MbapFraming> client;                                 // several requests may be outstanding at once
 *     uint8_t tx[MbapFraming::kMaxAduSize];
 *
 *     Started started = client.Start(Request::ReadHoldingRegisters(1, 0, 10), tx, now_ms, &OnRegisters, this);
 *     if (started.size != 0) socket_send(tx, started.size);       // otherwise started.status says why not
 *
 *     // when bytes arrive
 *     client.Process(ByteView(bytes, count), now_ms);             // calls OnRegisters(this, reply)
 *
 *     // when the timer fires
 *     client.Process(ByteView(), now_ms);                         // calls the handlers of requests that timed out
 *     uint32_t wait_ms;
 *     if (client.NextTimeout(now_ms, wait_ms)) arm_timer(wait_ms);
 *
 *     void OnRegisters(void *context, const Reply &reply) {
 *       if (reply.status == Status::kOk) use(reply.Registers());  // valid until the handler returns
 *     }
 *
 * A response is reported with the byte that completes it: nothing waits for a silent line or for a timer.
 */

namespace supermb {
namespace core {

/** @brief What a request expects back: how its response is checked, and which accessor of Reply applies. */
enum class ReplyKind : uint8_t {
  kAny,             /**< Not checked: Reply::pdu */
  kBits,            /**< 1, 2: Reply::Bits() */
  kRegisters,       /**< 3, 4, 23: Reply::Registers() */
  kEcho,            /**< 5, 6, 15, 16, 21, 22: the response repeats the request; nothing to read */
  kFifo,            /**< 24: Reply::Registers() */
  kEventCounter,    /**< 11: Reply::EventCounter() */
  kExceptionStatus, /**< 7: Reply::ExceptionStatus() */
  kCounted,         /**< 12, 17, 20: Reply::Data() is what follows the byte count */
  kDiagnostics,     /**< 8: Reply::Data() is what follows the sub-function */
  kDeviceId,        /**< 43/14: Reply::DeviceId() */
  kWideRegisters    /**< 3, 4 of wide registers: Reply::WideRegisters() */
};

/**
 * @brief One request, on any transport. Make it with the functions below and hand it to Client::Start().
 *
 * It refers to the arrays it is given and copies nothing, so they must exist until Start() returns. After that the
 * request and the arrays are no longer needed.
 */
struct Request {
  uint8_t unit_id;
  uint8_t function_code;
  ReplyKind expect;
  bool is_pdu;          /**< `data` is the complete PDU */
  bool is_wide;         /**< The registers are wide: 32 bits at each address */
  uint16_t address;     /**< Or the sub-function (8), the read address (23) or the file number (21) */
  uint16_t value;       /**< Or the quantity, the AND mask (22), the record number (21), or the high word (wide 6) */
  uint16_t extra;       /**< The OR mask (22), the write address (23) or the low word (wide 6) */
  WordOrder word_order; /**< Of the values in a write of wide registers */
  Span<const uint16_t> registers;
  Span<const uint32_t> wide_registers;
  Span<const bool> bits;
  Span<const FileRecordRef> records;
  ByteView data;

  static Request ReadCoils(uint8_t unit_id, uint16_t address, uint16_t count) {
    return Make(unit_id, FunctionCode::kReadCoils, ReplyKind::kBits, address, count);
  }
  static Request ReadDiscreteInputs(uint8_t unit_id, uint16_t address, uint16_t count) {
    return Make(unit_id, FunctionCode::kReadDI, ReplyKind::kBits, address, count);
  }
  static Request ReadHoldingRegisters(uint8_t unit_id, uint16_t address, uint16_t count) {
    return Make(unit_id, FunctionCode::kReadHR, ReplyKind::kRegisters, address, count);
  }
  static Request ReadInputRegisters(uint8_t unit_id, uint16_t address, uint16_t count) {
    return Make(unit_id, FunctionCode::kReadIR, ReplyKind::kRegisters, address, count);
  }
  static Request WriteSingleCoil(uint8_t unit_id, uint16_t address, bool value) {
    return Make(unit_id, FunctionCode::kWriteSingleCoil, ReplyKind::kEcho, address, value ? 1 : 0);
  }
  static Request WriteSingleRegister(uint8_t unit_id, uint16_t address, uint16_t value) {
    return Make(unit_id, FunctionCode::kWriteSingleReg, ReplyKind::kEcho, address, value);
  }
  static Request WriteMultipleCoils(uint8_t unit_id, uint16_t address, Span<const bool> values) {
    Request request = Make(unit_id, FunctionCode::kWriteMultCoils, ReplyKind::kEcho, address, 0);
    request.bits = values;
    return request;
  }
  static Request WriteMultipleRegisters(uint8_t unit_id, uint16_t address, Span<const uint16_t> values) {
    Request request = Make(unit_id, FunctionCode::kWriteMultRegs, ReplyKind::kEcho, address, 0);
    request.registers = values;
    return request;
  }
  static Request MaskWriteRegister(uint8_t unit_id, uint16_t address, uint16_t and_mask, uint16_t or_mask) {
    Request request = Make(unit_id, FunctionCode::kMaskWriteReg, ReplyKind::kEcho, address, and_mask);
    request.extra = or_mask;
    return request;
  }
  /** @brief Function code 23: the device writes first, then reads. */
  static Request ReadWriteRegisters(uint8_t unit_id, uint16_t read_address, uint16_t read_count, uint16_t write_address,
                                    Span<const uint16_t> values) {
    Request request = Make(unit_id, FunctionCode::kReadWriteMultRegs, ReplyKind::kRegisters, read_address, read_count);
    request.extra = write_address;
    request.registers = values;
    return request;
  }
  static Request ReadFifoQueue(uint8_t unit_id, uint16_t address) {
    return Make(unit_id, FunctionCode::kReadFIFOQueue, ReplyKind::kFifo, address, 0);
  }
  static Request ReadExceptionStatus(uint8_t unit_id) {
    return Make(unit_id, FunctionCode::kReadExceptionStatus, ReplyKind::kExceptionStatus, 0, 0);
  }
  static Request Diagnostics(uint8_t unit_id, uint16_t sub_function, ByteView data = ByteView()) {
    Request request = Make(unit_id, FunctionCode::kDiagnostics, ReplyKind::kDiagnostics, sub_function, 0);
    request.data = data;
    return request;
  }
  static Request GetCommEventCounter(uint8_t unit_id) {
    return Make(unit_id, FunctionCode::kGetComEventCounter, ReplyKind::kEventCounter, 0, 0);
  }
  static Request GetCommEventLog(uint8_t unit_id) {
    return Make(unit_id, FunctionCode::kGetComEventLog, ReplyKind::kCounted, 0, 0);
  }
  static Request ReportServerId(uint8_t unit_id) {
    return Make(unit_id, FunctionCode::kReportSlaveID, ReplyKind::kCounted, 0, 0);
  }
  /** @brief Function code 20. Read the records from the reply with NextFileRecord(), starting from Reply::Data(). */
  static Request ReadFileRecords(uint8_t unit_id, Span<const FileRecordRef> records) {
    Request request = Make(unit_id, FunctionCode::kReadFileRecord, ReplyKind::kCounted, 0, 0);
    request.records = records;
    return request;
  }
  /** @brief Function code 21, one record. For several, build the PDU with AppendWriteFileRecord() and use Pdu(). */
  static Request WriteFileRecord(uint8_t unit_id, uint16_t file, uint16_t record, Span<const uint16_t> values) {
    Request request = Make(unit_id, FunctionCode::kWriteFileRecord, ReplyKind::kEcho, file, record);
    request.registers = values;
    return request;
  }
  /**
   * @brief Function code 43, MEI type 14: what the device says about itself. Read the answer with Reply::DeviceId().
   * @param object_id Where to start: 0, or DeviceId::next_object_id of a response that said more follows. With
   *        kIndividual, the one object to read.
   */
  static Request ReadDeviceIdentification(uint8_t unit_id, DeviceIdCode code = DeviceIdCode::kBasic,
                                          uint8_t object_id = 0) {
    return Make(unit_id, FunctionCode::kEncapsulatedInterface, ReplyKind::kDeviceId, object_id,
                static_cast<uint8_t>(code));
  }
  // Wide registers: 32 bits at each address, as in Enron (Daniel) Modbus. The quantity counts values, not halves of
  // them. For devices that keep a 32-bit value in two registers of 16 bits, use ReadHoldingRegisters() and
  // the others.

  /** @brief Function code 3 for up to 62 wide registers. */
  static Request ReadWideHoldingRegisters(uint8_t unit_id, uint16_t address, uint16_t count) {
    return MakeWide(Make(unit_id, FunctionCode::kReadHR, ReplyKind::kWideRegisters, address, count));
  }
  /** @brief Function code 4 for up to 62 wide registers. */
  static Request ReadWideInputRegisters(uint8_t unit_id, uint16_t address, uint16_t count) {
    return MakeWide(Make(unit_id, FunctionCode::kReadIR, ReplyKind::kWideRegisters, address, count));
  }
  /** @brief Function code 6 with four bytes of data. For a float, pass FloatToBits(value). */
  static Request WriteSingleWideRegister(uint8_t unit_id, uint16_t address, uint32_t value,
                                         WordOrder word_order = WordOrder::HighWordFirst) {
    Request request = MakeWide(
        Make(unit_id, FunctionCode::kWriteSingleReg, ReplyKind::kEcho, address, static_cast<uint16_t>(value >> 16)));
    request.extra = static_cast<uint16_t>(value & 0xFFFF);
    request.word_order = word_order;
    return request;
  }
  /** @brief Function code 16 for up to 61 wide registers. */
  static Request WriteMultipleWideRegisters(uint8_t unit_id, uint16_t address, Span<const uint32_t> values,
                                            WordOrder word_order = WordOrder::HighWordFirst) {
    Request request = MakeWide(Make(unit_id, FunctionCode::kWriteMultRegs, ReplyKind::kEcho, address, 0));
    request.wide_registers = values;
    request.word_order = word_order;
    return request;
  }

  /**
   * @brief Any PDU (function code and data), such as a user-defined function code.
   * @param expect How to check the response; kAny accepts whatever the device answers with that function code
   */
  static Request Pdu(uint8_t unit_id, ByteView pdu, ReplyKind expect = ReplyKind::kAny) {
    Request request = Make(unit_id, static_cast<FunctionCode>(pdu.empty() ? 0 : pdu[0]), expect, 0, 0);
    request.is_pdu = true;
    request.data = pdu;
    return request;
  }

 private:
  static Request Make(uint8_t unit_id, FunctionCode function_code, ReplyKind expect, uint16_t address, uint16_t value) {
    Request request;
    request.unit_id = unit_id;
    request.function_code = static_cast<uint8_t>(function_code);
    request.expect = expect;
    request.is_pdu = false;
    request.is_wide = false;
    request.address = address;
    request.value = value;
    request.extra = 0;
    request.word_order = WordOrder::HighWordFirst;
    return request;
  }
  static Request MakeWide(Request request) {
    request.is_wide = true;
    return request;
  }
};

/**
 * @brief Write the PDU of `request` into `out`.
 * @return The PDU size, or 0 if the request breaks a protocol limit or does not fit
 */
inline size_t BuildRequest(const Request &request, ByteOrder order, ByteSpan out) {
  if (request.is_pdu) {
    if (request.data.empty() || request.data.size() > kMaxPduSize || out.size() < request.data.size()) {
      return 0;
    }
    memmove(out.data(), request.data.data(), request.data.size());
    return request.data.size();
  }
  const FunctionCode function_code = static_cast<FunctionCode>(request.function_code);
  switch (function_code) {
    case FunctionCode::kReadCoils:
    case FunctionCode::kReadDI:
    case FunctionCode::kReadHR:
    case FunctionCode::kReadIR:
      if (request.is_wide) {
        return BuildReadWideRequest(function_code, request.address, request.value, order, out);
      }
      return BuildReadRequest(function_code, request.address, request.value, order, out);
    case FunctionCode::kWriteSingleCoil:
      return BuildWriteSingleCoil(request.address, request.value != 0, order, out);
    case FunctionCode::kWriteSingleReg:
      if (request.is_wide) {
        return BuildWriteSingleWideRegister(request.address,
                                            (static_cast<uint32_t>(request.value) << 16) | request.extra, order,
                                            request.word_order, out);
      }
      return BuildWriteSingleRegister(request.address, request.value, order, out);
    case FunctionCode::kWriteMultCoils:
      return BuildWriteMultipleCoils(request.address, request.bits, order, out);
    case FunctionCode::kWriteMultRegs:
      if (request.is_wide) {
        return BuildWriteMultipleWideRegisters(request.address, request.wide_registers, order, request.word_order, out);
      }
      return BuildWriteMultipleRegisters(request.address, request.registers, order, out);
    case FunctionCode::kMaskWriteReg:
      return BuildMaskWriteRegister(request.address, request.value, request.extra, order, out);
    case FunctionCode::kReadWriteMultRegs:
      return BuildReadWriteRegisters(request.address, request.value, request.extra, request.registers, order, out);
    case FunctionCode::kReadFIFOQueue:
      return BuildReadFifo(request.address, order, out);
    case FunctionCode::kDiagnostics:
      return BuildDiagnostics(request.address, request.data, order, out);
    case FunctionCode::kReadFileRecord:
      return BuildReadFileRecords(request.records, order, out);
    case FunctionCode::kWriteFileRecord:
      return AppendWriteFileRecord(request.address, request.value, request.registers, order, out, 0);
    case FunctionCode::kReadExceptionStatus:
    case FunctionCode::kGetComEventCounter:
    case FunctionCode::kGetComEventLog:
    case FunctionCode::kReportSlaveID:
      return BuildSimpleRequest(function_code, out);
    case FunctionCode::kEncapsulatedInterface:
      return request.value > 0xFF ? 0
                                  : BuildReadDeviceId(static_cast<DeviceIdCode>(request.value),
                                                      static_cast<uint8_t>(request.address), out);
    default:
      return 0;
  }
}

/** @brief How a request ended. The views point into the client, and stay valid as described at Client::Poll(). */
struct Reply {
  Reply()
      : id(0),
        status(Status::kInvalidArgument),
        exception(ExceptionCode::kNone),
        unit_id(0),
        function_code(0),
        context(nullptr),
        kind(ReplyKind::kAny),
        count(0),
        order(ByteOrder::BigEndian) {}

  uint16_t id;   /**< Started::id of the request */
  Status status; /**< kOk, kException, kTimeout, kMalformedResponse, kFramingError, or what Abort() was given */
  ExceptionCode exception; /**< The device's exception code after kException */
  uint8_t unit_id;
  uint8_t function_code;
  void *context; /**< As given to Start() */
  ByteView pdu;  /**< The response PDU if one arrived (kOk, kException, kMalformedResponse); empty for a broadcast */
  ReplyKind kind;
  uint16_t count; /**< Quantity that was requested, for bits and registers; for kDeviceId, the code */
  ByteOrder order;

  /** @brief Registers read with function code 3, 4, 23 or 24. Empty unless the status is kOk. */
  RegisterView Registers() const {
    RegisterView registers;
    if (status == Status::kOk && kind == ReplyKind::kRegisters) {
      (void)ParseRegisters(pdu, count, order, registers);
    } else if (status == Status::kOk && kind == ReplyKind::kFifo) {
      (void)ParseFifo(pdu, order, registers);
    }
    return registers;
  }

  /** @brief Wide registers (32 bits at each address) read with function code 3 or 4. Empty unless the status is kOk. */
  WideRegisterView WideRegisters() const {
    WideRegisterView registers;
    if (status == Status::kOk && kind == ReplyKind::kWideRegisters) {
      (void)ParseWideRegisters(pdu, count, order, registers);
    }
    return registers;
  }

  /** @brief Coils or discrete inputs read with function code 1 or 2. Empty unless the status is kOk. */
  BitView Bits() const {
    BitView bits;
    if (status == Status::kOk && kind == ReplyKind::kBits) {
      (void)ParseBits(pdu, count, bits);
    }
    return bits;
  }

  /**
   * @brief What follows the function code and, where the response has one, its byte count or sub-function.
   *
   * For 8 (diagnostics) the data field, for 12 the event log, for 17 the server id, for 20 the records, to be read
   * with NextFileRecord(). Empty unless the status is kOk.
   */
  ByteView Data() const {
    if (status != Status::kOk) {
      return ByteView();
    }
    switch (kind) {
      case ReplyKind::kBits:
      case ReplyKind::kRegisters:
      case ReplyKind::kWideRegisters:
      case ReplyKind::kCounted:
        return pdu.Skip(2);
      case ReplyKind::kDiagnostics:
        return pdu.Skip(3);
      case ReplyKind::kFifo:
        return pdu.Skip(5);
      default:
        return pdu.Skip(1);
    }
  }

  /**
   * @brief The device identification read with function code 43/14: take its objects with DeviceId::Next().
   *        Without objects unless the status is kOk.
   */
  core::DeviceId DeviceId() const {
    core::DeviceId identification;
    if (status == Status::kOk && kind == ReplyKind::kDeviceId) {
      (void)ParseDeviceId(pdu, identification);
    }
    return identification;
  }

  /** @brief The eight exception status outputs read with function code 7. 0 unless the status is kOk. */
  uint8_t ExceptionStatus() const {
    return status == Status::kOk && kind == ReplyKind::kExceptionStatus && pdu.size() == 2 ? pdu[1] : uint8_t{0};
  }

  /** @brief Status word (0 = ready, 0xFFFF = busy) and event count read with function code 11. */
  bool EventCounter(uint16_t &status_word, uint16_t &event_count) const {
    return status == Status::kOk && kind == ReplyKind::kEventCounter &&
           ParseEventCounter(pdu, order, status_word, event_count) == Status::kOk;
  }
};

/** @brief Called when a request ends. `reply` and its views are valid until the function returns. */
typedef void (*ReplyFunction)(void *context, const Reply &reply);

/** @brief What Client::Start() returns. */
struct Started {
  size_t size;   /**< Bytes to transmit from `tx`; 0 if the request was not started */
  uint16_t id;   /**< Identifies the request in its Reply. Over TCP and UDP it is the transaction id. */
  Status status; /**< kPending if started; otherwise kInvalidArgument or kBusy */
};

/**
 * @brief An event-driven client for any framing; see the top of this file for an example.
 *
 * It has no I/O, clock, heap or thread of its own, so it runs unchanged in an interrupt-driven main loop, an RTOS
 * task, a reactor (epoll, asio, libuv, Qt) or a blocking loop. Time is any millisecond counter that wraps at 32 bits.
 *
 * Over TCP and UDP up to MaxPending requests can be outstanding at once (pipelining): responses are matched by
 * transaction id, in whatever order they arrive. On a serial line (RTU, ASCII) the protocol allows one request at a
 * time, and Start() refuses a second with kBusy until the first has been reported.
 *
 * Every request that Start() accepts is reported exactly once: by its function, if it has one, and through Poll().
 *
 * Not thread-safe: call it from one thread, or guard it with a lock.
 *
 * @tparam MaxPending Requests that can be outstanding at once; each costs a few dozen bytes
 */
template <typename Framing, size_t MaxPending = (Framing::kHasTransactionId ? 8 : 1)>
class Client {
 public:
  explicit Client(ByteOrder order = ByteOrder::BigEndian)
      : decoder_(Direction::kResponse, order),
        timeout_ms_(1000),
        next_id_(0),
        order_(order),
        flush_(false),
        counters_() {
    for (size_t i = 0; i < MaxPending; ++i) {
      slots_[i].state = State::kFree;
    }
  }

  /** @brief Response timeout of the requests started from now on. Default 1000 ms; 0 waits forever. */
  void SetTimeout(uint32_t timeout_ms) { timeout_ms_ = timeout_ms; }
  uint32_t GetTimeout() const { return timeout_ms_; }

  /**
   * @brief Have `function` told every frame that Start() encodes and all bytes that Poll() and Process() are given.
   *        A null function, the default, turns tracing off.
   */
  void SetTrace(TraceFunction function, void *context = nullptr) { tracer_.Set(function, context); }

  /** @brief How the requests so far have ended, and what else has been received. */
  ClientCounters Counters() const {
    ClientCounters counters = counters_;
    counters.bad_frames = decoder_.Errors();
    return counters;
  }
  void ResetCounters() {
    counters_ = ClientCounters();
    decoder_.ResetErrors();
  }

  /**
   * @brief Start a request.
   * @param request What to ask; only used during this call
   * @param tx Buffer of at least Framing::kMaxAduSize bytes that receives the frame to transmit
   * @param now_ms The time; the response timeout counts from here
   * @param function Called when the request ends, from within Poll() or Process(); may be null
   * @param context Passed to `function` and returned in the Reply
   * @return Started::size bytes to transmit from `tx`, or size 0 and the reason in Started::status
   */
  Started Start(const Request &request, ByteSpan tx, uint32_t now_ms, ReplyFunction function = nullptr,
                void *context = nullptr) {
    Started started = {0, 0, Status::kInvalidArgument};
    Slot *const slot = FreeSlot();
    if (slot == nullptr) {
      started.status = Status::kBusy;
      return started;
    }
    const ByteSpan body = tx.Skip(Framing::kPduOffset);
    const size_t pdu_size = BuildRequest(request, order_, body);
    if (pdu_size == 0) {
      return started;
    }
    // What the response has to repeat is kept before framing the PDU, which ASCII does in place
    slot->expect = request.expect;
    RememberEcho(*slot, ByteView(body.data(), pdu_size));
    const bool wide_write = IsWideWriteRequest(ByteView(body.data(), pdu_size));
    const uint16_t id = NextId();
    const size_t size = Framing::Encode(Adu(request.unit_id, id, ByteView(body.data(), pdu_size)), tx);
    if (size == 0) {
      return started;
    }
    slot->function = function;
    slot->context = context;
    slot->started_ms = now_ms;
    slot->timeout_ms = timeout_ms_;
    slot->id = id;
    slot->count = request.value;
    slot->unit_id = request.unit_id;
    slot->function_code = request.function_code;
    slot->status = Status::kOk;
    // Nobody answers a broadcast, so it is complete once sent. Over TCP, unit 0 means the device itself, which does.
    const bool broadcast = !Framing::kHasTransactionId && request.unit_id == 0 &&
                           IsBroadcastableWrite(static_cast<FunctionCode>(request.function_code));
    slot->state = broadcast ? State::kFinished : State::kPending;
    // Whatever arrived on a serial line before this request cannot be its response
    flush_ = flush_ || !Framing::kHasTransactionId;
    // On such a line this is the only request there is, so its response is the only one that has to be recognized
    decoder_.SetWideWrites(wide_write ? &Client::ExpectWideWrite : nullptr);
    started.size = size;
    started.id = id;
    started.status = Status::kPending;
    ++counters_.requests;
    tracer_.Sent(ByteView(tx.data(), size));
    return started;
  }

  /**
   * @brief Hand over received bytes (possibly none) and the time, and collect the next request that has ended.
   *
   * Call it until it returns false. A request ends when its response arrives, when it times out, when the stream
   * turns out not to be Modbus, or on Abort(). If the request has a function, that is called before Poll() returns.
   *
   * @param in Received bytes; advanced past what was consumed
   * @param reply How the request ended. Its views are valid until the next call of Poll(), Process(), NotifyIdle(),
   *        Abort() or Reset(), and on a serial line until the next Start().
   * @return true if `reply` was filled in, false once `in` is used up and nothing more has ended
   */
  bool Poll(ByteView &in, uint32_t now_ms, Reply &reply) {
    Flush();
    if (TakeFinished(reply)) {
      return true;
    }
    while (NextFrame(in)) {
      if (Match(decoder_.Frame(), reply)) {
        return true;
      }
    }
    return Conclude(now_ms, reply);
  }

  /** @brief Poll() until nothing more has ended: for use with functions, which receive the replies. */
  void Process(ByteView in, uint32_t now_ms) {
    Reply reply;
    while (Poll(in, now_ms, reply)) {
    }
  }

  /**
   * @brief Report a silent serial line (RTU: at least 3.5 character times) or the end of a datagram (UDP).
   *
   * Optional. On RTU it lets a response be found behind noise at once, where it would otherwise wait for more bytes
   * or the timeout. Otherwise it behaves like Poll() without bytes.
   */
  bool NotifyIdle(uint32_t now_ms, Reply &reply) {
    Flush();
    if (TakeFinished(reply)) {
      return true;
    }
    while (decoder_.NotifyIdle()) {
      if (Match(decoder_.Frame(), reply)) {
        return true;
      }
    }
    return Conclude(now_ms, reply);
  }

  /**
   * @brief When Poll() next has to be called if no bytes arrive.
   * @param wait_ms Milliseconds from `now_ms` until the earliest request times out; 0 if something is due now
   * @return false if there is nothing to wait for: no request is outstanding, or none of them has a timeout
   */
  bool NextTimeout(uint32_t now_ms, uint32_t &wait_ms) const {
    bool found = false;
    for (size_t i = 0; i < MaxPending; ++i) {
      const Slot &slot = slots_[i];
      uint32_t remaining = 0;
      if (slot.state == State::kPending && slot.timeout_ms != 0) {
        const uint32_t elapsed = now_ms - slot.started_ms;
        remaining = elapsed >= slot.timeout_ms ? 0 : slot.timeout_ms - elapsed;
      } else if (slot.state != State::kFinished) {
        continue;
      }
      if (!found || remaining < wait_ms) {
        wait_ms = remaining;
      }
      found = true;
    }
    return found;
  }

  /** @brief Requests that have been started and not yet reported. */
  size_t Outstanding() const {
    size_t count = 0;
    for (size_t i = 0; i < MaxPending; ++i) {
      count += slots_[i].state != State::kFree ? 1 : 0;
    }
    return count;
  }

  /** @brief Bytes that can be read next without running past the end of the current frame. */
  size_t BytesWanted() const { return decoder_.BytesWanted(); }

  /**
   * @brief End every outstanding request with `status`, and forget what was received: for a lost connection.
   *
   * The requests are reported by the following calls of Poll() or Process(), like any other.
   */
  void Abort(Status status = Status::kTransportError) {
    FinishAll(status);
    decoder_.Reset();
    flush_ = false;
  }

  /** @brief Forget every outstanding request, without reporting it, and everything received. */
  void Reset() {
    for (size_t i = 0; i < MaxPending; ++i) {
      slots_[i].state = State::kFree;
    }
    decoder_.Reset();
    flush_ = false;
  }

 private:
  enum class State : uint8_t { kFree, kPending, kFinished };

  // The longest response that repeats its request and is compared byte by byte: mask write register
  enum { kEchoBytes = 7 };

  struct Slot {
    ReplyFunction function;
    void *context;
    uint32_t started_ms;
    uint32_t timeout_ms;
    uint16_t id;
    uint16_t count;
    uint16_t echo_crc;
    uint8_t unit_id;
    uint8_t function_code;
    uint8_t echo_size;
    uint8_t echo[kEchoBytes];
    ReplyKind expect;
    State state;
    Status status; /**< Of a finished slot */
  };

  Slot *FreeSlot() {
    Slot *free_slot = nullptr;
    for (size_t i = 0; i < MaxPending; ++i) {
      if (slots_[i].state == State::kFree) {
        free_slot = free_slot != nullptr ? free_slot : &slots_[i];
      } else if (!Framing::kHasTransactionId) {
        return nullptr;  // a serial line carries one request at a time
      }
    }
    return free_slot;
  }

  /** @brief A transaction id that no outstanding request uses. */
  uint16_t NextId() {
    for (;;) {
      const uint16_t id = ++next_id_;
      bool used = false;
      for (size_t i = 0; i < MaxPending; ++i) {
        used = used || (slots_[i].state != State::kFree && slots_[i].id == id);
      }
      if (!used) {
        return id;
      }
    }
  }

  /**
   * Write responses repeat some or all of the request (see WriteEchoSize()), and diagnostics its sub-function. Up to
   * kEchoBytes are kept as they are. A file record write can be 253 bytes, which is too much to keep for every request:
   * its length and CRC-16 are kept instead.
   */
  static void RememberEcho(Slot &slot, ByteView pdu) {
    size_t size = 0;
    if (slot.expect == ReplyKind::kDiagnostics) {
      size = 3;
    } else if (slot.expect == ReplyKind::kEcho) {
      size = WriteEchoSize(pdu);
    }
    size = size < pdu.size() ? size : pdu.size();
    slot.echo_size = static_cast<uint8_t>(size);
    slot.echo_crc = Crc16(pdu.First(size));
    memcpy(slot.echo, pdu.data(), size < kEchoBytes ? size : static_cast<size_t>(kEchoBytes));
  }

  static bool ExpectWideWrite(void * /*context*/, uint8_t /*unit_id*/, uint16_t /*address*/) { return true; }

  static bool EchoMatches(const Slot &slot, ByteView pdu) {
    if (slot.echo_size <= kEchoBytes) {
      return memcmp(pdu.data(), slot.echo, slot.echo_size) == 0;
    }
    return Crc16(pdu) == slot.echo_crc;
  }

  Status Check(const Slot &slot, ByteView pdu) const {
    RegisterView registers;
    WideRegisterView wide_registers;
    BitView bits;
    ByteView data;
    DeviceId id;
    switch (slot.expect) {
      case ReplyKind::kBits:
        return ParseBits(pdu, slot.count, bits);
      case ReplyKind::kRegisters:
        return ParseRegisters(pdu, slot.count, order_, registers);
      case ReplyKind::kWideRegisters:
        return ParseWideRegisters(pdu, slot.count, order_, wide_registers);
      case ReplyKind::kFifo:
        return ParseFifo(pdu, order_, registers);
      case ReplyKind::kCounted:
        return ParseCounted(pdu, data);
      case ReplyKind::kEventCounter:
        return pdu.size() == 5 ? Status::kOk : Status::kMalformedResponse;
      case ReplyKind::kExceptionStatus:
        return pdu.size() == 2 ? Status::kOk : Status::kMalformedResponse;
      case ReplyKind::kEcho:
        return pdu.size() == slot.echo_size && EchoMatches(slot, pdu) ? Status::kOk : Status::kMalformedResponse;
      case ReplyKind::kDiagnostics:
        return pdu.size() >= slot.echo_size && EchoMatches(slot, pdu) ? Status::kOk : Status::kMalformedResponse;
      case ReplyKind::kDeviceId:
        // The response repeats what was asked for (unknown if the request was made from bytes)
        return ParseDeviceId(pdu, id) == Status::kOk && (slot.count == 0 || pdu[2] == slot.count)
                   ? Status::kOk
                   : Status::kMalformedResponse;
      default:
        return Status::kOk;
    }
  }

  void Flush() {
    if (flush_) {
      decoder_.Reset();
      flush_ = false;
    }
  }

  /** @brief Decode up to the next frame, and trace the bytes that took. */
  bool NextFrame(ByteView &in) {
    const ByteView before = in;
    const bool found = decoder_.Next(in);
    tracer_.Received(before.First(before.size() - in.size()));
    return found;
  }

  void Count(Status status) {
    switch (status) {
      case Status::kOk:
        ++counters_.ok;
        break;
      case Status::kException:
        ++counters_.exceptions;
        break;
      case Status::kTimeout:
        ++counters_.timeouts;
        break;
      case Status::kMalformedResponse:
        ++counters_.malformed;
        break;
      case Status::kFramingError:
        ++counters_.framing_errors;
        break;
      default:
        ++counters_.aborted;
        break;
    }
  }

  /** @brief Free `slot`, describe its end in `reply` and tell its function. */
  bool Report(Slot &slot, Status status, ByteView pdu, Reply &reply) {
    reply.id = slot.id;
    reply.status = status;
    reply.exception = status == Status::kException ? static_cast<ExceptionCode>(pdu[1]) : ExceptionCode::kNone;
    reply.unit_id = slot.unit_id;
    reply.function_code = slot.function_code;
    reply.context = slot.context;
    reply.pdu = pdu;
    reply.kind = slot.expect;
    reply.count = slot.count;
    reply.order = order_;
    Count(status);
    const ReplyFunction function = slot.function;
    slot.state = State::kFree;  // before the call, so that the function can start the next request
    if (function != nullptr) {
      function(reply.context, reply);
    }
    return true;
  }

  /** @brief Whether `adu` answers an outstanding request; if so, that request is reported. */
  bool Match(const Adu &adu, Reply &reply) {
    const uint8_t function_code = static_cast<uint8_t>(adu.pdu[0] & kFunctionCodeMask);
    for (size_t i = 0; i < MaxPending; ++i) {
      Slot &slot = slots_[i];
      if (slot.state != State::kPending) {
        continue;
      }
      const bool same = adu.unit_id == slot.unit_id && function_code == slot.function_code;
      if (Framing::kHasTransactionId ? adu.transaction_id != slot.id : !same) {
        continue;  // not for this request: a late response to one that timed out, or another device's
      }
      Status status = Status::kMalformedResponse;
      if (same && (adu.pdu[0] & kExceptionFunctionCodeMask) == 0) {
        status = Check(slot, adu.pdu);
      } else if (same && adu.pdu.size() >= 2) {
        status = Status::kException;
      }
      return Report(slot, status, adu.pdu, reply);
    }
    ++counters_.unexpected_frames;
    return false;
  }

  bool TakeFinished(Reply &reply) {
    for (size_t i = 0; i < MaxPending; ++i) {
      if (slots_[i].state == State::kFinished) {
        return Report(slots_[i], slots_[i].status, ByteView(), reply);
      }
    }
    return false;
  }

  void FinishAll(Status status) {
    for (size_t i = 0; i < MaxPending; ++i) {
      if (slots_[i].state == State::kPending) {
        slots_[i].state = State::kFinished;
        slots_[i].status = status;
      }
    }
  }

  /** @brief With the received bytes used up: requests that end because the stream is broken or their time is up. */
  bool Conclude(uint32_t now_ms, Reply &reply) {
    if (decoder_.Failed()) {
      FinishAll(Status::kFramingError);
      return TakeFinished(reply);
    }
    for (size_t i = 0; i < MaxPending; ++i) {
      Slot &slot = slots_[i];
      if (slot.state == State::kPending && slot.timeout_ms != 0 &&
          static_cast<uint32_t>(now_ms - slot.started_ms) >= slot.timeout_ms) {
        return Report(slot, Status::kTimeout, ByteView(), reply);
      }
    }
    return false;
  }

  typename Framing::Decoder decoder_;
  Slot slots_[MaxPending];
  uint32_t timeout_ms_;
  uint16_t next_id_;
  ByteOrder order_;
  bool flush_;
  ClientCounters counters_;
  Tracer tracer_;
};

}  // namespace core
}  // namespace supermb
