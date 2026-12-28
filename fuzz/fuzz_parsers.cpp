// libFuzzer target: the response parsers of the core, which are public and can be handed any bytes.
//
// The first three bytes pick the byte order and the count the caller expects, the fourth how long the request is.
// Then come the request PDU and the response to parse. (fuzz_event_client fuzzes the client itself, with framing.)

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
  WideRegisterView wide_registers;
  if (ParseWideRegisters(response, count, order, wide_registers) == Status::kOk) {
    Require(wide_registers.size() == count);
    for (size_t i = 0; i < wide_registers.size(); ++i) {
      sum += wide_registers[i];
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
  DeviceId id;
  if (ParseDeviceId(response, id) == Status::kOk) {
    // A list that was accepted holds exactly the objects it says, each within the response
    unsigned objects = 0;
    uint8_t object_id = 0;
    ByteView value;
    while (id.Next(object_id, value)) {
      ++objects;
      for (size_t i = 0; i < value.size(); ++i) {
        sum += value[i];
      }
    }
    Require(objects == id.object_count);
    Require(id.objects.empty());
    if (response.size() <= kMaxPduSize) {
      // What the client accepts, an RTU receiver can find the end of
      const PduLength length = DeterminePduLength(Direction::kResponse, response, order);
      Require(length.kind == PduLength::kKnown && length.size == response.size());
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

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  if (size < 4) {
    return 0;
  }
  const uint8_t mode = data[0];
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
  Parse(rest.First(rest.size() < kMaxPduSize ? rest.size() : kMaxPduSize), request, count, order);
  Parse(rest, request, count, order);  // and longer than any response can be
  return 0;
}
