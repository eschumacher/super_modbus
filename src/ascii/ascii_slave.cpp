#include "ascii/ascii_slave.hpp"
#include "transport/blocking_io.hpp"

namespace supermb {

RtuResponse AsciiSlave::Process(const RtuRequest &request) {
  return {request.GetSlaveId(), ExecutePdu(request.ToPdu())};
}

bool AsciiSlave::ProcessIncomingFrame(ByteTransport &transport, uint32_t timeout_ms) {
  return detail::ServeFrame<core::AsciiFraming>(server_, bank_, id_, transport, timeout_ms);
}

bool AsciiSlave::Poll(ByteTransport &transport, uint32_t wait_ms) {
  return detail::ServeFrame<core::AsciiFraming>(server_, bank_, id_, transport, detail::kPollTimeoutMs, false,
                                                &wait_ms);
}

}  // namespace supermb
