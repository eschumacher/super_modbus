#include "tcp/tcp_slave.hpp"
#include "transport/blocking_io.hpp"

namespace supermb {

TcpResponse TcpSlave::Process(const TcpRequest &request) {
  return {request.GetTransactionId(), request.GetUnitId(), ExecutePdu(request.ToPdu())};
}

bool TcpSlave::ProcessIncomingFrame(ByteTransport &transport, uint32_t timeout_ms) {
  return detail::ServeFrame<core::MbapFraming>(server_, bank_, id_, transport, timeout_ms, accept_any_unit_id_);
}

bool TcpSlave::Poll(ByteTransport &transport, uint32_t wait_ms) {
  return detail::ServeFrame<core::MbapFraming>(server_, bank_, id_, transport, detail::kPollTimeoutMs,
                                               accept_any_unit_id_, &wait_ms);
}

}  // namespace supermb
