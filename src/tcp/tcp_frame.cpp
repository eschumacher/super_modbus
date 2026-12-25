#include <cstdint>
#include <optional>
#include <span>
#include <vector>
#include "common/byte_helpers.hpp"
#include "common/function_code.hpp"
#include "tcp/tcp_frame.hpp"
#include "tcp/tcp_request.hpp"
#include "tcp/tcp_response.hpp"

namespace supermb {

namespace {

constexpr size_t kLengthEnd = 6;  // the MBAP length field counts the bytes that follow it

uint16_t Field(std::span<const uint8_t> frame, size_t offset) {
  return DecodeU16(frame[offset], frame[offset + 1], ByteOrder::BigEndian);
}

std::vector<uint8_t> Encode(uint16_t transaction_id, uint8_t unit_id, const std::vector<uint8_t> &pdu) {
  const auto length = static_cast<uint16_t>(1 + pdu.size());  // Unit ID + PDU
  std::vector<uint8_t> frame{GetHighByte(transaction_id), GetLowByte(transaction_id), 0,      0,
                             GetHighByte(length),         GetLowByte(length),         unit_id};
  frame.insert(frame.end(), pdu.begin(), pdu.end());
  return frame;
}

/** @brief The PDU of a frame, or nothing if the header is invalid or the frame is shorter than it says. */
std::optional<std::span<const uint8_t>> ExtractPdu(std::span<const uint8_t> frame) {
  if (frame.size() < kLengthEnd + 2 || Field(frame, 2) != 0) {
    return {};
  }
  const size_t length = Field(frame, 4);
  if (length < 2 || frame.size() < kLengthEnd + length) {
    return {};
  }
  return frame.subspan(kLengthEnd + 1, length - 1);
}

}  // namespace

std::vector<uint8_t> TcpFrame::EncodeRequest(const TcpRequest &request) {
  return Encode(request.GetTransactionId(), request.GetUnitId(), request.ToPdu());
}

std::vector<uint8_t> TcpFrame::EncodeResponse(const TcpResponse &response) {
  return Encode(response.GetTransactionId(), response.GetUnitId(), response.ToPdu());
}

std::optional<TcpRequest> TcpFrame::DecodeRequest(std::span<const uint8_t> frame, ByteOrder byte_order) {
  const auto pdu = ExtractPdu(frame);
  if (!pdu.has_value()) {
    return {};
  }
  TcpRequest request({Field(frame, 0), frame[kLengthEnd], static_cast<FunctionCode>((*pdu)[0])}, byte_order);
  request.SetRawData(pdu->subspan(1));
  return request;
}

std::optional<TcpResponse> TcpFrame::DecodeResponse(std::span<const uint8_t> frame) {
  const auto pdu = ExtractPdu(frame);
  if (!pdu.has_value() || (((*pdu)[0] & kExceptionFunctionCodeMask) != 0 && pdu->size() < 2)) {
    return {};
  }
  return TcpResponse(Field(frame, 0), frame[kLengthEnd], *pdu);
}

size_t TcpFrame::GetMinFrameSize(FunctionCode function_code) {
  // Base size: MBAP header (7) + function_code (1) = 8 bytes
  // Some function codes have minimum data requirements
  switch (function_code) {
    case FunctionCode::kReadHR:
    case FunctionCode::kReadIR:
    case FunctionCode::kReadCoils:
    case FunctionCode::kReadDI:
    case FunctionCode::kWriteSingleReg:
    case FunctionCode::kWriteSingleCoil:
      return kMinFrameSize + 4;  // + address (2) + count/value (2)
    default:
      return kMinFrameSize;
  }
}

bool TcpFrame::IsRequestFrameComplete(std::span<const uint8_t> frame) {
  if (frame.size() < kMbapHeaderSize) {
    return false;  // Need at least MBAP header
  }

  return frame.size() >= kLengthEnd + Field(frame, 4);
}

bool TcpFrame::IsResponseFrameComplete(std::span<const uint8_t> frame) {
  // Same logic as request frame
  return IsRequestFrameComplete(frame);
}

}  // namespace supermb
