// libFuzzer target: the frame functions and Process() of the blocking classes.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>
#include "super_modbus/super_modbus.hpp"

namespace {

template <typename SlaveT>
void Populate(SlaveT &slave) {
  slave.AddHoldingRegisters({0, 130});
  slave.AddInputRegisters({0, 130});
  slave.AddCoils({0, 64});
  slave.AddDiscreteInputs({0, 64});
  slave.AddFloatRange(1000, 8);
  slave.SetFIFOQueue(0, {1, 2, 3});
  slave.SetFIFOQueue(1, std::vector<uint16_t>(40, 9));
}

void Check(bool condition) {
  if (!condition) {
    __builtin_trap();
  }
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  using namespace supermb;  // NOLINT(google-build-using-namespace)
  if (size < 3) {
    return 0;
  }
  // The first byte picks the byte order and whether the rest is the frame itself or the unit id, function code and
  // data of a request that is framed correctly first: mutation rarely produces a valid CRC or LRC
  const ByteOrder order = (data[0] & 1) != 0 ? ByteOrder::LittleEndian : ByteOrder::BigEndian;
  const bool framed = (data[0] & 2) != 0;
  const std::span<const uint8_t> input(data + 1, size - 1);
  WireFormatOptions options;
  options.byte_order = order;

  std::vector<uint8_t> rtu(input.begin(), input.end());
  std::vector<uint8_t> tcp(input.begin(), input.end());
  std::string ascii(input.begin(), input.end());
  if (framed) {
    RtuRequest serial({input[0], static_cast<FunctionCode>(input[1])}, order);
    serial.SetRawData(input.subspan(2));
    rtu = RtuFrame::EncodeRequest(serial);
    ascii = AsciiFrame::EncodeRequest(serial);
    TcpRequest network({0x1234, input[0], static_cast<FunctionCode>(input[1])}, order);
    network.SetRawData(input.subspan(2));
    tcp = TcpFrame::EncodeRequest(network);
  }

  (void)RtuFrame::IsRequestFrameComplete(rtu);
  (void)RtuFrame::IsResponseFrameComplete(rtu);
  if (const auto request = RtuFrame::DecodeRequest(rtu, order)) {
    // What decodes must encode to the same bytes
    Check(RtuFrame::EncodeRequest(*request) == rtu);
    RtuSlave slave(request->GetSlaveId(), options);
    Populate(slave);
    const RtuResponse response = slave.Process(*request);
    const auto decoded = RtuFrame::DecodeResponse(RtuFrame::EncodeResponse(response));
    Check(decoded.has_value() && decoded->IsException() == response.IsException());
    (void)request->GetAddressSpan();
  }
  (void)RtuFrame::DecodeResponse(rtu);

  (void)TcpFrame::IsRequestFrameComplete(tcp);
  (void)TcpFrame::IsResponseFrameComplete(tcp);
  if (const auto request = TcpFrame::DecodeRequest(tcp, order)) {
    // The length field says where the frame ends; what follows belongs to the next one
    const auto encoded = TcpFrame::EncodeRequest(*request);
    Check(encoded.size() <= tcp.size() && std::equal(encoded.begin(), encoded.end(), tcp.begin()));
    TcpSlave slave(request->GetUnitId(), options);
    Populate(slave);
    const TcpResponse response = slave.Process(*request);
    const auto decoded = TcpFrame::DecodeResponse(TcpFrame::EncodeResponse(response));
    Check(decoded.has_value() && decoded->GetTransactionId() == request->GetTransactionId());
  }
  (void)TcpFrame::DecodeResponse(tcp);

  if (const auto request = AsciiFrame::DecodeRequest(ascii, order)) {
    AsciiSlave slave(request->GetSlaveId(), options);
    Populate(slave);
    const RtuResponse response = slave.Process(*request);
    Check(AsciiFrame::DecodeResponse(AsciiFrame::EncodeResponse(response)).has_value());
  }
  (void)AsciiFrame::DecodeResponse(ascii);
  return 0;
}
