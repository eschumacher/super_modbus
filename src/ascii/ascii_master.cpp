#include <cstdint>
#include <optional>
#include "ascii/ascii_master.hpp"
#include "transport/blocking_io.hpp"

namespace supermb {

core::Status AsciiMaster::Exchange(uint8_t unit_id, core::ByteView request, core::ByteView &response,
                                   ExceptionCode &exception, uint32_t timeout_ms) {
  const core::Status status = detail::Exchange(client_, transport_, core::Adu(unit_id, 0, request), timeout_ms);
  response = client_.Response();
  exception = client_.Exception();
  return status;
}

std::optional<RtuResponse> AsciiMaster::SendRequest(const RtuRequest &request, uint32_t timeout_ms) {
  core::ByteView response;
  const core::Status status = Transact(request.GetSlaveId(), request.ToPdu(), response, timeout_ms);
  if (status != core::Status::kOk && status != core::Status::kException) {
    return {};
  }
  if (response.empty()) {  // broadcast: sent, and nobody answers
    RtuResponse sent(request.GetSlaveId(), request.GetFunctionCode());
    sent.SetExceptionCode(ExceptionCode::kAcknowledge);
    return sent;
  }
  return RtuResponse(request.GetSlaveId(), std::span<const uint8_t>(response.data(), response.size()));
}

}  // namespace supermb
