#include <cstdint>
#include <optional>
#include <span>
#include <vector>
#include "common/byte_helpers.hpp"
#include "common/crc16.hpp"
#include "common/function_code.hpp"
#include "core/pdu.hpp"
#include "rtu/rtu_frame.hpp"
#include "rtu/rtu_request.hpp"
#include "rtu/rtu_response.hpp"

namespace supermb {

namespace {

std::vector<uint8_t> Encode(uint8_t slave_id, const std::vector<uint8_t> &pdu) {
  std::vector<uint8_t> frame{slave_id};
  frame.insert(frame.end(), pdu.begin(), pdu.end());
  const uint16_t crc = CalculateCrc16(frame);
  frame.push_back(GetLowByte(crc));
  frame.push_back(GetHighByte(crc));
  return frame;
}

bool IsComplete(core::Direction direction, std::span<const uint8_t> frame) {
  if (frame.size() < 2) {
    return false;  // Need at least slave_id and function_code
  }
  const auto length = core::DeterminePduLength(direction, frame.subspan(1), ByteOrder::BigEndian);
  if (length.kind == core::PduLength::kUnknown) {
    return frame.size() >= 4 && VerifyCrc16(frame);
  }
  return length.kind == core::PduLength::kKnown && frame.size() >= length.size + 3;
}

}  // namespace

std::vector<uint8_t> RtuFrame::EncodeRequest(const RtuRequest &request) {
  return Encode(request.GetSlaveId(), request.ToPdu());
}

std::vector<uint8_t> RtuFrame::EncodeResponse(const RtuResponse &response) {
  return Encode(response.GetSlaveId(), response.ToPdu());
}

std::optional<RtuRequest> RtuFrame::DecodeRequest(std::span<const uint8_t> frame, ByteOrder byte_order) {
  if (frame.size() < kMinFrameSize || !VerifyCrc16(frame)) {
    return {};
  }
  RtuRequest request({frame[0], static_cast<FunctionCode>(frame[1])}, byte_order);
  request.SetRawData(frame.subspan(2, frame.size() - kMinFrameSize));
  return request;
}

std::optional<RtuResponse> RtuFrame::DecodeResponse(std::span<const uint8_t> frame) {
  if (frame.size() < kMinFrameSize || !VerifyCrc16(frame)) {
    return {};
  }
  return RtuResponse(frame[0], frame.subspan(1, frame.size() - 3));
}

size_t RtuFrame::GetMinFrameSize(FunctionCode function_code) {
  // Base size: slave_id (1) + function_code (1) + CRC (2) = 4 bytes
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

bool RtuFrame::IsRequestFrameComplete(std::span<const uint8_t> frame) {
  return IsComplete(core::Direction::kRequest, frame);
}

bool RtuFrame::IsResponseFrameComplete(std::span<const uint8_t> frame) {
  return IsComplete(core::Direction::kResponse, frame);
}

}  // namespace supermb
