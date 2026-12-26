#include "common/slave_base.hpp"
#include "transport/blocking_io.hpp"

namespace supermb {

template <typename Framing>
bool BasicSlave<Framing>::Poll(ByteTransport &transport, uint32_t wait_ms) {
  return detail::ServeFrame<Framing>(server_, bank_, id_, transport, detail::kPollTimeoutMs, accept_any_unit_id_,
                                     &wait_ms, counters_, tracer_);
}

template <typename Framing>
bool BasicSlave<Framing>::ProcessIncomingFrame(ByteTransport &transport, uint32_t timeout_ms) {
  return detail::ServeFrame<Framing>(server_, bank_, id_, transport, timeout_ms, accept_any_unit_id_, nullptr,
                                     counters_, tracer_);
}

template class BasicSlave<core::RtuFraming>;
template class BasicSlave<core::AsciiFraming>;
template class BasicSlave<core::MbapFraming>;

}  // namespace supermb
