#include "ascii/ascii_frame.hpp"
#include "common/function_code.hpp"
#include "common/lrc8.hpp"
#include "rtu/rtu_request.hpp"
#include "rtu/rtu_response.hpp"
#include <cctype>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace supermb {

std::string AsciiFrame::BytesToHex(std::span<const uint8_t> bytes) {
  static constexpr char kHexChars[] = "0123456789ABCDEF";
  std::string result;
  result.reserve(bytes.size() * 2);
  for (uint8_t b : bytes) {
    result += kHexChars[(b >> 4) & 0x0F];
    result += kHexChars[b & 0x0F];
  }
  return result;
}

std::optional<std::vector<uint8_t>> AsciiFrame::HexToBytes(std::string_view hex) {
  if (hex.size() % 2 != 0) {
    return {};
  }
  std::vector<uint8_t> result;
  result.reserve(hex.size() / 2);
  for (size_t i = 0; i < hex.size(); i += 2) {
    auto hexCharToNibble = [](char c) -> std::optional<int> {
      if (c >= '0' && c <= '9') {
        return c - '0';
      }
      char uc = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
      if (uc >= 'A' && uc <= 'F') {
        return uc - 'A' + 10;
      }
      return {};
    };
    auto hi = hexCharToNibble(hex[i]);
    auto lo = hexCharToNibble(hex[i + 1]);
    if (!hi.has_value() || !lo.has_value()) {
      return {};
    }
    result.push_back(static_cast<uint8_t>((*hi << 4) | *lo));
  }
  return result;
}

namespace {

std::string Encode(uint8_t slave_id, const std::vector<uint8_t> &pdu) {
  std::vector<uint8_t> bytes{slave_id};
  bytes.insert(bytes.end(), pdu.begin(), pdu.end());
  bytes.push_back(CalculateLrc8(bytes));
  return AsciiFrame::kStartByte + AsciiFrame::BytesToHex(bytes) + AsciiFrame::kCr + AsciiFrame::kLf;
}

/** @brief Slave id and PDU of a frame, or nothing if it is malformed or its LRC is wrong. */
std::optional<std::vector<uint8_t>> Decode(std::string_view frame) {
  if (frame.empty() || frame.front() != AsciiFrame::kStartByte) {
    return {};
  }
  const std::string_view body = frame.substr(1);
  auto bytes = AsciiFrame::HexToBytes(body.substr(0, body.find(AsciiFrame::kCr)));
  if (!bytes.has_value() || bytes->size() < 3 || !VerifyLrc8(*bytes)) {  // slave_id + function_code + LRC
    return {};
  }
  bytes->pop_back();
  return bytes;
}

}  // namespace

std::string AsciiFrame::EncodeRequest(const RtuRequest &request) {
  return Encode(request.GetSlaveId(), request.ToPdu());
}

std::string AsciiFrame::EncodeResponse(const RtuResponse &response) {
  return Encode(response.GetSlaveId(), response.ToPdu());
}

std::optional<RtuRequest> AsciiFrame::DecodeRequest(std::string_view frame, ByteOrder byte_order) {
  const auto bytes = Decode(frame);
  if (!bytes.has_value()) {
    return {};
  }
  RtuRequest request({(*bytes)[0], static_cast<FunctionCode>((*bytes)[1])}, byte_order);
  request.SetRawData(std::span(*bytes).subspan(2));
  return request;
}

std::optional<RtuResponse> AsciiFrame::DecodeResponse(std::string_view frame) {
  const auto bytes = Decode(frame);
  if (!bytes.has_value()) {
    return {};
  }
  return RtuResponse((*bytes)[0], std::span(*bytes).subspan(1));
}

}  // namespace supermb
