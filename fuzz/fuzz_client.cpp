// libFuzzer target: everything a client can receive in answer to a request, over every framing.
//
// The first byte picks the framing and how the input is used, the second how the stream is cut into reads, the third
// how long the request is. Then come the request PDU and what the "device" sends back: a raw byte stream, or a PDU
// that is framed correctly first so that the response parsers are reached.

#include <stddef.h>
#include <stdint.h>
#include "fuzz_model.hpp"

namespace {

using namespace supermb::core;  // NOLINT(google-build-using-namespace)
using fuzz::Require;

/** @brief Run every parser over a response and read everything it hands back. */
void Parse(ByteView response, ByteView request, uint16_t count, supermb::ByteOrder order) {
  unsigned sum = 0;
  ByteView data;
  if (ParseCounted(response, data) == Status::kOk) {
    for (size_t i = 0; i < data.size(); ++i) {
      sum += data[i];
    }
    // File records: as many as will come out
    RegisterView record;
    ByteView rest = data;
    while (NextFileRecord(rest, static_cast<uint16_t>(count % 8), order, record) == Status::kOk) {
      for (size_t i = 0; i < record.size(); ++i) {
        sum += record[i];
      }
    }
  }
  RegisterView registers;
  if (ParseRegisters(response, count, order, registers) == Status::kOk) {
    Require(registers.size() == count);
    for (size_t i = 0; i < registers.size(); ++i) {
      sum += registers[i];
    }
  }
  BitView bits;
  if (ParseBits(response, count, bits) == Status::kOk) {
    Require(bits.size() == count);
    for (size_t i = 0; i < bits.size(); ++i) {
      sum += bits[i] ? 1U : 0U;
    }
  }
  if (ParseFifo(response, order, registers) == Status::kOk) {
    Require(registers.size() <= kMaxFifoRegisters);
    for (size_t i = 0; i < registers.size(); ++i) {
      sum += registers[i];
    }
  }
  uint16_t status = 0;
  uint16_t events = 0;
  (void)ParseEventCounter(response, order, status, events);
  (void)ParseWriteEcho(response, request);
  // Read what was parsed, so that the sanitizers see every value
  static volatile unsigned sink;
  sink = sum + status + events;
  (void)sink;
}

template <typename Framing>
void Run(ByteView request, ByteView stream, size_t chunk, uint8_t unit_id, uint16_t count, supermb::ByteOrder order) {
  ClientSession<Framing> client(order);
  uint8_t tx[Framing::kMaxAduSize];
  const size_t tx_size = client.Begin(Adu(unit_id, 0x1234, request), tx, 1000, 50);
  Require(tx_size <= Framing::kMaxAduSize);
  if (tx_size == 0) {
    Require(client.GetStatus() == Status::kInvalidArgument);
    return;
  }
  uint32_t now_ms = 1000;
  while (!stream.empty() && client.GetStatus() == Status::kPending) {
    const size_t size = chunk == 0 || chunk > stream.size() ? stream.size() : chunk;
    ByteView in = stream.First(size);
    stream = stream.Skip(size);
    Require(client.BytesWanted() >= 1);
    (void)client.Poll(in, now_ms);
    Require(in.empty() || client.GetStatus() != Status::kPending);
  }
  // Whatever arrived, the request ends when its time is up
  ByteView nothing;
  const Status status = client.Poll(nothing, now_ms + 50);
  Require(status != Status::kPending);
  const ByteView response = client.Response();
  if (status == Status::kOk && !response.empty()) {
    Require(response.size() <= kMaxPduSize);
    Require(response[0] == request[0]);
    Parse(response, request, count, order);
  } else if (status == Status::kException) {
    Require(response.size() >= 2 && (response[0] & 0x80) != 0);
  }
}

/** @brief Frame the response PDU the way a device would, behind a frame for somebody else. */
template <typename Framing>
void RunFramed(ByteView request, ByteView response, size_t chunk, uint16_t count, supermb::ByteOrder order) {
  uint8_t stream[2 * Framing::kMaxAduSize];
  const size_t other = Framing::Encode(Adu(2, 0x1234, response), stream);
  const size_t own = Framing::Encode(Adu(1, 0x1234, response), ByteSpan(stream + other, sizeof(stream) - other));
  if (other != 0 && own != 0) {
    Run<Framing>(request, ByteView(stream, other + own), chunk, 1, count, order);
  }
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  if (size < 4) {
    return 0;
  }
  const uint8_t mode = data[0];
  const size_t chunk = data[1];
  const uint16_t count = static_cast<uint16_t>(data[2] * 8U + (mode >> 5));  // 0 to 2047
  ByteView rest(data + 4, size - 4);
  const size_t request_size = data[3] < rest.size() ? data[3] : rest.size();
  const ByteView request = rest.First(request_size);
  rest = rest.Skip(request_size);
  if (request.empty()) {
    return 0;
  }
  const supermb::ByteOrder order =
      (mode & 0x08) != 0 ? supermb::ByteOrder::LittleEndian : supermb::ByteOrder::BigEndian;
  const uint8_t unit_id = (mode & 0x10) != 0 ? 0 : 1;
  switch (mode & 0x07) {
    case 0:
      Run<RtuFraming>(request, rest, chunk, unit_id, count, order);
      break;
    case 1:
      Run<AsciiFraming>(request, rest, chunk, unit_id, count, order);
      break;
    case 2:
      Run<MbapFraming>(request, rest, chunk, unit_id, count, order);
      break;
    case 3:
      Parse(rest, request, count, order);
      break;
    default: {
      const ByteView response = rest.First(rest.size() < kMaxPduSize ? rest.size() : kMaxPduSize);
      if (!response.empty()) {
        RunFramed<RtuFraming>(request, response, chunk, count, order);
        RunFramed<AsciiFraming>(request, response, chunk, count, order);
        RunFramed<MbapFraming>(request, response, chunk, count, order);
      }
      break;
    }
  }
  return 0;
}
