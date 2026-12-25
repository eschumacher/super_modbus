#include <cstdint>
#include <optional>
#include "rtu/rtu_master.hpp"
#include "transport/blocking_io.hpp"

namespace supermb {

core::Status RtuMaster::Exchange(uint8_t unit_id, core::ByteView request, core::ByteView &response,
                                 ExceptionCode &exception, uint32_t timeout_ms) {
  const core::Status status = detail::Exchange(client_, transport_, core::Adu(unit_id, 0, request), timeout_ms);
  response = client_.Response();
  exception = client_.Exception();
  return status;
}

std::optional<RtuResponse> RtuMaster::SendRequest(const RtuRequest &request, uint32_t timeout_ms) {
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

std::optional<RtuResponse> RtuMaster::ReceiveResponse(uint8_t expected_slave_id, uint32_t timeout_ms) {
  core::RtuFraming::Decoder decoder(core::Direction::kResponse, options_.byte_order);
  if (!detail::ReadFrame<core::RtuFraming>(decoder, transport_, timeout_ms)) {
    return {};
  }
  const core::Adu adu = decoder.Frame();
  if (adu.unit_id != expected_slave_id) {
    return {};
  }
  return RtuResponse(adu.unit_id, std::span<const uint8_t>(adu.pdu.data(), adu.pdu.size()));
}

}  // namespace supermb
