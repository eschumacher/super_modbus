#include "rtu/rtu_slave.hpp"
#include "transport/blocking_io.hpp"

namespace supermb {

RtuResponse RtuSlave::Process(const RtuRequest &request) {
  return {request.GetSlaveId(), ExecutePdu(request.ToPdu())};
}

bool RtuSlave::ProcessIncomingFrame(ByteTransport &transport, uint32_t timeout_ms) {
  return detail::ServeFrame<core::RtuFraming>(server_, bank_, id_, transport, timeout_ms);
}

bool RtuSlave::Poll(ByteTransport &transport) {
  return transport.HasData() && ProcessIncomingFrame(transport, detail::kPollTimeoutMs);
}

}  // namespace supermb
