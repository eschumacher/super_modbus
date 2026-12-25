#include <cstdint>
#include <optional>
#include "tcp/tcp_master.hpp"
#include "transport/blocking_io.hpp"

namespace supermb {

core::Status TcpMaster::Exchange(uint8_t unit_id, core::ByteView request, core::ByteView &response,
                                 ExceptionCode &exception, uint32_t timeout_ms) {
  const core::Adu adu(unit_id, GetNextTransactionId(), request);
  const core::Status status = detail::Exchange(client_, transport_, adu, timeout_ms);
  response = client_.Response();
  exception = client_.Exception();
  return status;
}

std::optional<TcpResponse> TcpMaster::SendRequest(const TcpRequest &request, uint32_t timeout_ms) {
  // The caller chose the transaction id, so this does not go through Transact()
  const std::vector<uint8_t> pdu = request.ToPdu();
  const core::Adu adu(request.GetUnitId(), request.GetTransactionId(), pdu);
  const core::Status status = detail::Exchange(client_, transport_, adu, timeout_ms);
  RecordOutcome(status, client_.Exception());
  if (status != core::Status::kOk && status != core::Status::kException) {
    return {};
  }
  const core::ByteView response = client_.Response();
  return TcpResponse(request.GetTransactionId(), request.GetUnitId(),
                     core::Span<const uint8_t>(response.data(), response.size()));
}

std::optional<TcpResponse> TcpMaster::ReceiveResponse(uint16_t expected_transaction_id, uint32_t timeout_ms) {
  core::MbapFraming::Decoder decoder(core::Direction::kResponse, options_.byte_order);
  if (!detail::ReadFrame<core::MbapFraming>(decoder, transport_, timeout_ms)) {
    return {};
  }
  const core::Adu adu = decoder.Frame();
  if (adu.transaction_id != expected_transaction_id) {
    return {};
  }
  return TcpResponse(adu.transaction_id, adu.unit_id, core::Span<const uint8_t>(adu.pdu.data(), adu.pdu.size()));
}

}  // namespace supermb
