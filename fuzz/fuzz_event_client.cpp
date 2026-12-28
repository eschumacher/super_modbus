// libFuzzer target: the event-driven client, over every framing.
//
// The input is a script. The first byte picks the framing and the register byte order; then each step starts a
// request, delivers bytes (raw, or a response framed for one of the outstanding requests, answered by a real server
// or made up), lets time pass, reports a silent line, or aborts. Throughout, every request that was started must be
// reported exactly once, and whatever a reply hands out must be readable.

#include <stddef.h>
#include <stdint.h>
#include "fuzz_model.hpp"

namespace {

using namespace supermb::core;  // NOLINT(google-build-using-namespace)
using fuzz::Require;

/** @brief Takes bytes off the front of the input; zeros once it is used up. */
class Input {
 public:
  Input(const uint8_t *data, size_t size)
      : rest_(data, size) {}
  bool Empty() const { return rest_.empty(); }
  uint8_t Byte() {
    if (rest_.empty()) {
      return 0;
    }
    const uint8_t byte = rest_[0];
    rest_ = rest_.Skip(1);
    return byte;
  }
  uint16_t Word() {
    const uint16_t high = Byte();
    return static_cast<uint16_t>(high << 8 | Byte());
  }
  ByteView Bytes(size_t count) {
    const ByteView bytes = rest_.First(count);
    rest_ = rest_.Skip(bytes.size());
    return bytes;
  }

 private:
  ByteView rest_;
};

template <typename Framing>
class Session {
 public:
  enum { kMaxPending = 3 };

  explicit Session(supermb::ByteOrder order)
      : client_(order),
        server_(model_, 1, order),
        order_(order),
        now_ms_(0xFFFFFF00U),  // so that the clock wraps during the run
        started_(0),
        reported_(0),
        delivered_(0),
        traced_sent_(0),
        traced_received_(0) {
    client_.SetTrace(&Session::Trace, this);
  }

  void Run(Input &input) {
    while (!input.Empty()) {
      const uint8_t step = input.Byte();
      switch (step & 0x07) {
        case 0:
        case 1:
          Start(input, step);
          break;
        case 2:
          Deliver(input.Bytes(input.Byte()), static_cast<size_t>(step >> 3));
          break;
        case 3:
          Respond(input, step);
          break;
        case 4:
          now_ms_ += static_cast<uint32_t>(step >> 3) * 8;
          Deliver(ByteView(), 0);
          break;
        case 5: {
          Reply reply;
          while (client_.NotifyIdle(now_ms_, reply)) {
            Look(reply);
          }
          break;
        }
        case 6:
          client_.Abort((step & 0x08) != 0 ? Status::kTransportError : Status::kTimeout);
          break;
        default:
          client_.SetTimeout(static_cast<uint32_t>(step >> 3) * 4);  // 0 waits forever
          break;
      }
      Require(client_.Outstanding() <= kMaxPending);
      Require(started_ == reported_ + client_.Outstanding());
      CheckCounters();
    }
    // However the script went, an abort ends every request
    client_.Abort();
    Deliver(ByteView(), 0);
    Require(client_.Outstanding() == 0);
    Require(started_ == reported_);
    CheckCounters();
    uint32_t wait_ms = 0;
    Require(!client_.NextTimeout(now_ms_, wait_ms));
  }

 private:
  struct Sent {
    uint16_t id;
    uint8_t unit_id;
    uint8_t frame[Framing::kMaxAduSize];
    size_t size;
  };

  static void OnReply(void *context, const Reply &reply) {
    Session &session = *static_cast<Session *>(context);
    ++session.reported_;
    session.Look(reply);
    for (size_t i = 0; i < kMaxPending; ++i) {
      if (session.sent_[i].size != 0 && session.sent_[i].id == reply.id) {
        session.sent_[i].size = 0;
        return;
      }
    }
    Require(false);  // a reply to a request that was never started, or a second one
  }

  /** @brief Read everything a reply offers, so that the sanitizers see it. */
  void Look(const Reply &reply) {
    Require(reply.status != Status::kPending && reply.status != Status::kBusy &&
            reply.status != Status::kInvalidArgument);
    Require(reply.pdu.size() <= kMaxPduSize);
    unsigned sum = 0;
    for (size_t i = 0; i < reply.pdu.size(); ++i) {
      sum += reply.pdu[i];
    }
    const RegisterView registers = reply.Registers();
    for (size_t i = 0; i < registers.size(); ++i) {
      sum += registers[i];
    }
    const WideRegisterView wide_registers = reply.WideRegisters();
    for (size_t i = 0; i < wide_registers.size(); ++i) {
      sum += wide_registers[i];
    }
    const BitView bits = reply.Bits();
    for (size_t i = 0; i < bits.size(); ++i) {
      sum += bits[i] ? 1U : 0U;
    }
    ByteView data = reply.Data();
    for (size_t i = 0; i < data.size(); ++i) {
      sum += data[i];
    }
    RegisterView record;
    while (NextFileRecord(data, static_cast<uint16_t>(reply.count % 8), order_, record) == Status::kOk) {
      for (size_t i = 0; i < record.size(); ++i) {
        sum += record[i];
      }
    }
    uint16_t status_word = 0;
    uint16_t event_count = 0;
    (void)reply.EventCounter(status_word, event_count);
    sum += reply.ExceptionStatus() + status_word + event_count;
    if (reply.status == Status::kOk) {
      Require(reply.exception == supermb::ExceptionCode::kNone);
      Require(reply.kind != ReplyKind::kBits || bits.size() == reply.count);
      Require(reply.kind != ReplyKind::kRegisters || registers.size() == reply.count);
      Require(reply.kind != ReplyKind::kWideRegisters || wide_registers.size() == reply.count);
      Require(reply.pdu.empty() || reply.pdu[0] == reply.function_code);
    } else if (reply.status == Status::kException) {
      Require(reply.pdu.size() >= 2 && reply.pdu[0] == (reply.function_code | 0x80));
    } else {
      Require(registers.size() == 0 && wide_registers.size() == 0 && bits.size() == 0 && data.empty());
    }
    static volatile unsigned sink;
    sink = sum;
    (void)sink;
  }

  void Start(Input &input, uint8_t step) {
    const uint8_t unit_id = (step & 0x80) != 0 ? 0 : 1;
    const uint16_t address = input.Byte();
    const uint16_t count = static_cast<uint16_t>(input.Byte() % 12);
    uint16_t registers[12];
    uint32_t wide_registers[12];
    bool bits[12];
    for (size_t i = 0; i < 12; ++i) {
      registers[i] = static_cast<uint16_t>(address * 31U + i);
      wide_registers[i] = registers[i] * 65537U;
      bits[i] = ((address >> (i % 8)) & 1) != 0;
    }
    const FileRecordRef records[2] = {{4, address, count}, {4, 0, 1}};
    Request request = Request::ReadHoldingRegisters(unit_id, address, count);
    switch ((step >> 3) & 0x0F) {
      case 0:
        request = Request::ReadCoils(unit_id, address, static_cast<uint16_t>(count * 180));
        break;
      case 1:
        request = Request::ReadInputRegisters(unit_id, address, static_cast<uint16_t>(count * 12));
        break;
      case 2:
        request = Request::WriteSingleCoil(unit_id, address, count % 2 != 0);
        break;
      case 3:
        request = Request::WriteSingleRegister(unit_id, address, input.Word());
        break;
      case 4:
        request = Request::WriteMultipleCoils(unit_id, address, Span<const bool>(bits, count));
        break;
      case 5:
        request = Request::WriteMultipleRegisters(unit_id, address, Span<const uint16_t>(registers, count));
        break;
      case 6:
        request = Request::MaskWriteRegister(unit_id, address, input.Word(), input.Word());
        break;
      case 7:
        request = Request::ReadWriteRegisters(unit_id, address, count, address, Span<const uint16_t>(registers, 2));
        break;
      case 8:
        request = Request::ReadFifoQueue(unit_id, address);
        break;
      case 9:
        request = Request::Diagnostics(unit_id, count, input.Bytes(count));
        break;
      case 10:
        request = count % 2 != 0 ? Request::GetCommEventCounter(unit_id) : Request::GetCommEventLog(unit_id);
        break;
      case 11:
        request = count % 2 != 0 ? Request::ReportServerId(unit_id) : Request::ReadExceptionStatus(unit_id);
        break;
      case 12:
        request = Request::ReadFileRecords(unit_id, Span<const FileRecordRef>(records, 1U + count % 2));
        break;
      case 13:
        request = Request::WriteFileRecord(unit_id, 4, address, Span<const uint16_t>(registers, count));
        break;
      case 14:
        request = Request::Pdu(unit_id, input.Bytes(input.Byte()), static_cast<ReplyKind>(count % 11));
        break;
      case 15:
        // Also codes there are none of, which must be refused
        request = Request::ReadDeviceIdentification(unit_id, static_cast<supermb::core::DeviceIdCode>(count % 6),
                                                    static_cast<uint8_t>(address));
        break;
      default:
        break;
    }
    if ((step & 0x07) == 1) {
      // Some of the requests for registers, for the addresses where the server has 32 bits at each
      const uint16_t wide_address = static_cast<uint16_t>(fuzz::Model::kFirstWide + address);
      const supermb::WordOrder word_order =
          address % 2 != 0 ? supermb::WordOrder::LowWordFirst : supermb::WordOrder::HighWordFirst;
      switch ((step >> 3) & 0x0F) {
        case 1:
          request = Request::ReadWideInputRegisters(unit_id, wide_address, static_cast<uint16_t>(count * 6));
          break;
        case 3:
          request = Request::WriteSingleWideRegister(unit_id, wide_address, wide_registers[1], word_order);
          break;
        case 5:
          request = Request::WriteMultipleWideRegisters(unit_id, wide_address,
                                                        Span<const uint32_t>(wide_registers, count), word_order);
          break;
        case 7:
          request = Request::ReadWideHoldingRegisters(unit_id, wide_address, count);
          break;
        default:
          break;
      }
    }
    Sent *sent = nullptr;
    for (size_t i = 0; i < kMaxPending; ++i) {
      sent = sent == nullptr && sent_[i].size == 0 ? &sent_[i] : sent;
    }
    uint8_t spare[Framing::kMaxAduSize];
    const Started started =
        client_.Start(request, sent != nullptr ? ByteSpan(sent->frame) : ByteSpan(spare), now_ms_, &OnReply, this);
    Require(started.size <= Framing::kMaxAduSize);
    Require((started.size != 0) == (started.status == Status::kPending));
    Require(started.status == Status::kPending || started.status == Status::kBusy ||
            started.status == Status::kInvalidArgument);
    if (started.size != 0) {
      Require(sent != nullptr);  // otherwise more are outstanding than the client has room for
      sent->id = started.id;
      sent->unit_id = request.unit_id;
      sent->size = started.size;
      ++started_;
    }
  }

  /** @brief Hand bytes to the client, `chunk` at a time (0: all at once). */
  static void Trace(void *session, const supermb::core::TraceEvent &event) {
    Session &self = *static_cast<Session *>(session);
    Require(!event.bytes.empty());
    if (event.kind == supermb::core::TraceKind::kSent) {
      ++self.traced_sent_;
    } else {
      self.traced_received_ += event.bytes.size();
    }
  }

  /** @brief The counters agree with what was started, reported and delivered; no byte is traced twice. */
  void CheckCounters() const {
    const supermb::core::ClientCounters counters = client_.Counters();
    Require(counters.requests == started_);
    Require(counters.ok + counters.exceptions + counters.timeouts + counters.malformed + counters.framing_errors +
                counters.aborted ==
            reported_);
    Require(traced_sent_ == started_);
    Require(traced_received_ <= delivered_);
  }

  void Deliver(ByteView stream, size_t chunk) {
    delivered_ += stream.size();
    do {
      const size_t size = chunk == 0 || chunk > stream.size() ? stream.size() : chunk;
      client_.Process(stream.First(size), now_ms_);
      stream = stream.Skip(size);
    } while (!stream.empty());
  }

  /** @brief Answer an outstanding request: with what a server says to it, or with a PDU from the input. */
  void Respond(Input &input, uint8_t step) {
    const Sent &sent = sent_[(step >> 3) % kMaxPending];
    uint8_t frame[Framing::kMaxAduSize];
    size_t size = 0;
    if ((step & 0x80) != 0 && sent.size != 0) {
      ByteView request(sent.frame, sent.size);
      size = server_.Process(request, frame);
    } else {
      const ByteView pdu = input.Bytes(input.Byte());
      const uint8_t unit_id = (step & 0x40) != 0 ? 2 : sent.unit_id;
      size = Framing::Encode(Adu(unit_id, sent.id, pdu), frame);
    }
    Deliver(ByteView(frame, size), 0);
  }

  Client<Framing, kMaxPending> client_;
  fuzz::Model model_;
  ServerSession<Framing> server_;
  supermb::ByteOrder order_;
  uint32_t now_ms_;
  size_t started_;
  size_t reported_;
  size_t delivered_;
  size_t traced_sent_;
  size_t traced_received_;
  Sent sent_[kMaxPending] = {};
};

template <typename Framing>
void RunSession(Input &input, supermb::ByteOrder order) {
  Session<Framing> session(order);
  session.Run(input);
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  if (size < 2) {
    return 0;
  }
  Input input(data + 1, size - 1);
  const supermb::ByteOrder order =
      (data[0] & 0x08) != 0 ? supermb::ByteOrder::LittleEndian : supermb::ByteOrder::BigEndian;
  switch (data[0] % 3) {
    case 0:
      RunSession<RtuFraming>(input, order);
      break;
    case 1:
      RunSession<AsciiFraming>(input, order);
      break;
    default:
      RunSession<MbapFraming>(input, order);
      break;
  }
  return 0;
}
