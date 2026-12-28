// libFuzzer target: everything a server can be sent, over every framing.
//
// The first byte picks the framing and how the input is used, the second how the stream is cut into reads. What follows
// is either the raw byte stream, or a PDU that is framed correctly first: mutation rarely produces a valid CRC, and
// without one the request handlers would never be reached. With the top bit of the first byte set, the server answers
// for two units and has a request function, which the request itself tells what to decide.

#include <stddef.h>
#include <stdint.h>
#include "fuzz_model.hpp"

namespace {

using namespace supermb::core;  // NOLINT(google-build-using-namespace)
using fuzz::Require;

bool IsWideWrite(void * /*context*/, uint8_t /*unit_id*/, uint16_t address) {
  return fuzz::Model::IsWide(address);
}

/** @brief A reply must be one well-formed frame carrying a PDU that answers `function_code`, if that is known. */
template <typename Framing>
void CheckReply(const uint8_t *reply, size_t size) {
  Require(size > Framing::kPduOffset && size <= Framing::kMaxAduSize);
  typename Framing::Decoder decoder(Direction::kResponse);
  decoder.SetWideWrites(&IsWideWrite);
  ByteView in(reply, size);
  bool found = decoder.Next(in);
  if (!found) {
    found = decoder.NotifyIdle();  // RTU: responses whose length only the line going quiet reveals
  }
  Require(found || !Framing::kHasTransactionId);
  if (found) {
    const Adu adu = decoder.Frame();
    Require(!adu.pdu.empty() && adu.pdu.size() <= kMaxPduSize);
  }
}

/** @brief A request function that does each of the things it may do, and answers what it put off at once. */
template <typename Framing>
struct Gate {
  static RequestDecision Ask(void *gate, const RequestInfo &request) {
    Require(!request.pdu.empty() && request.pdu[0] == request.function_code);
    Require(Framing::kHasTransactionId || request.transaction_id == 0);
    Require(!request.broadcast || (!Framing::kHasTransactionId && request.unit_id == 0));
    switch ((request.pdu.size() + request.function_code) % 5) {
      case 0:
        return RequestDecision::Refuse(supermb::ExceptionCode::kServerDeviceBusy);
      case 1:
        return RequestDecision::Ignore();
      case 2: {
        // The request as its own answer: any PDU has to come back out as one frame, or as none for a broadcast
        const Gate &self = *static_cast<Gate *>(gate);
        uint8_t frame[Framing::kMaxAduSize];
        const size_t size = self.session->EncodeReply(request.Id(), request.pdu, frame);
        Require((size == 0) == request.broadcast);
        if (size != 0) {
          CheckReply<Framing>(frame, size);
        }
        const size_t exception =
            self.session->EncodeException(request.Id(), supermb::ExceptionCode::kAcknowledge, frame);
        Require((exception == 0) == request.broadcast);
        return RequestDecision::Later();
      }
      default:
        return RequestDecision::Execute();
    }
  }
  ServerSession<Framing> *session;
};

template <typename Framing>
void Serve(ByteView stream, size_t chunk, bool idle, bool any_unit, bool units) {
  fuzz::Model model;
  fuzz::Model second;
  UnitTable<3> table;
  (void)table.Add(1, model);
  (void)table.Add(2, second);
  ServerSession<Framing> one(model, 1);
  ServerSession<Framing> several(table);
  ServerSession<Framing> &session = units ? several : one;
  Gate<Framing> gate = {&session};
  if (units) {
    session.SetOnRequest(&Gate<Framing>::Ask, &gate);
  }
  session.SetAcceptAnyUnitId(any_unit);
  uint8_t reply[Framing::kMaxAduSize];
  while (!stream.empty()) {
    const size_t count = chunk == 0 || chunk > stream.size() ? stream.size() : chunk;
    ByteView in = stream.First(count);
    stream = stream.Skip(count);
    while (const size_t size = session.Process(in, reply)) {
      CheckReply<Framing>(reply, size);
    }
    Require(in.empty() || session.Failed());  // a stream that is not Modbus is given up on, not read to the end
    if (idle) {
      while (const size_t size = session.NotifyIdle(reply)) {
        CheckReply<Framing>(reply, size);
      }
    }
    if (session.Failed()) {
      session.Reset();
    }
  }
  // Every valid frame ended in exactly one of these, or was answered
  const ServerCounters counters = session.Counters();
  Require(counters.replies + counters.broadcasts <= counters.requests + 2 * counters.deferred);
  Require(units || counters.deferred == 0);
}

/** @brief Frame the PDU correctly, twice in a row, and serve it. */
template <typename Framing>
void ServeFramed(ByteView pdu, uint8_t unit_id, size_t chunk, bool units) {
  uint8_t stream[2 * Framing::kMaxAduSize];
  const size_t size = Framing::Encode(Adu(unit_id, 0x1234, pdu), stream);
  if (size == 0) {
    return;
  }
  memcpy(stream + size, stream, size);
  Serve<Framing>(ByteView(stream, 2 * size), chunk, false, false, units);
}

void Execute(ByteView request, supermb::ByteOrder order, size_t report_size) {
  fuzz::Model model;
  model.SetReportSize(report_size);
  Server server(order);
  uint8_t response[kMaxPduSize];
  for (int i = 0; i < 2; ++i) {  // twice: the second request sees what the first one wrote and logged
    const size_t size = server.ProcessPdu(model, request, response);
    Require(size <= kMaxPduSize);
    Require(request.empty() ? size == 0 : size >= 1);
    if (size > 0) {
      Require((response[0] & 0x7F) == (request[0] & 0x7F));
      Require((response[0] & 0x80) == 0 || size == 2);
    }
  }
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  if (size < 2) {
    return 0;
  }
  const uint8_t mode = data[0];
  const size_t chunk = data[1];
  const ByteView payload(data + 2, size - 2);
  const bool idle = (mode & 0x10) != 0;
  const bool any_unit = (mode & 0x20) != 0;
  const bool units = (mode & 0x80) != 0;
  switch (mode & 0x07) {
    case 0:
      Serve<RtuFraming>(payload, chunk, idle, any_unit, units);
      break;
    case 1:
      Serve<AsciiFraming>(payload, chunk, idle, any_unit, units);
      break;
    case 2:
      Serve<MbapFraming>(payload, chunk, idle, any_unit, units);
      break;
    case 3:
      Execute(payload, (mode & 0x10) != 0 ? supermb::ByteOrder::LittleEndian : supermb::ByteOrder::BigEndian,
              chunk * 2);
      break;
    default: {
      const ByteView pdu = payload.First(payload.size() < kMaxPduSize ? payload.size() : kMaxPduSize);
      const uint8_t unit_id = (mode & 0x40) != 0 ? 0 : static_cast<uint8_t>(1 + (mode >> 4 & 1));
      ServeFramed<RtuFraming>(pdu, unit_id, chunk, units);
      ServeFramed<AsciiFraming>(pdu, unit_id, chunk, units);
      ServeFramed<MbapFraming>(pdu, unit_id, chunk, units);
      break;
    }
  }
  return 0;
}
