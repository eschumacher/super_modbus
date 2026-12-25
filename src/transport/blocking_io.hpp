#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include "core/client.hpp"
#include "core/server.hpp"
#include "transport/byte_transport.hpp"

/**
 * @file blocking_io.hpp
 * @brief Internal: drives the I/O-free core from a ByteTransport. The only place that reads a clock; all waiting
 *        happens inside ByteTransport::Read().
 */

namespace supermb::detail {

/** @brief How long Poll() gives a request to arrive completely once its first bytes are there. */
inline constexpr uint32_t kPollTimeoutMs = 100;

/** @brief Milliseconds from an arbitrary origin, wrapping at 32 bits as the core expects. */
inline uint32_t NowMs() {
  const auto now = std::chrono::steady_clock::now().time_since_epoch();
  return static_cast<uint32_t>(std::chrono::duration_cast<std::chrono::milliseconds>(now).count());
}

/** @brief What is left of `timeout_ms` (0 = no limit) since `start_ms`, in the terms of ByteTransport::Read(). */
inline uint32_t Remaining(uint32_t start_ms, uint32_t timeout_ms) {
  if (timeout_ms == 0) {
    return kWaitForever;
  }
  const uint32_t elapsed = NowMs() - start_ms;
  return elapsed >= timeout_ms ? 0 : timeout_ms - elapsed;
}

/**
 * @brief Read one frame into `decoder`.
 *
 * Never asking for more than the current frame needs leaves any following frame in the transport, so decoders need not
 * outlive a call.
 *
 * @param timeout_ms For the whole frame; 0 = no limit
 * @param start_wait_ms If given, first wait this long (as ByteTransport::Read() understands it) for the frame to
 *        start, and give up if it does not; `timeout_ms` then counts from its first bytes
 * @return false on timeout, transport failure, a connection closed by the peer or an invalid stream
 */
template <typename Framing>
bool ReadFrame(typename Framing::Decoder &decoder, ByteTransport &transport, uint32_t timeout_ms,
               const uint32_t *start_wait_ms = nullptr) {
  std::array<uint8_t, Framing::kMaxAduSize> buffer{};
  bool waiting_for_start = start_wait_ms != nullptr;
  uint32_t start = NowMs();
  while (!decoder.Failed()) {
    const uint32_t wait_ms = waiting_for_start ? *start_wait_ms : Remaining(start, timeout_ms);
    if (wait_ms == 0 && !waiting_for_start) {
      break;  // the time is up
    }
    const size_t wanted = std::min(decoder.BytesWanted(), buffer.size());
    const int count = transport.Read(core::ByteSpan(buffer.data(), wanted), wait_ms);
    if (count < 0 || (count == 0 && waiting_for_start)) {
      return false;
    }
    if (waiting_for_start) {
      waiting_for_start = false;
      start = NowMs();
    }
    core::ByteView received(buffer.data(), static_cast<size_t>(count));
    if (decoder.Next(received)) {
      return true;
    }
  }
  // A valid frame may still be waiting behind bytes that looked like the start of a longer one
  return !decoder.Failed() && decoder.NotifyIdle();
}

/** @brief Read one request, execute it and send any reply. @return true if a request was executed */
template <typename Framing>
bool ServeFrame(core::Server &server, core::DataModel &model, uint8_t unit_id, ByteTransport &transport,
                uint32_t timeout_ms, bool accept_any_unit = false, const uint32_t *start_wait_ms = nullptr) {
  typename Framing::Decoder decoder(core::Direction::kRequest, server.GetByteOrder());
  if (!ReadFrame<Framing>(decoder, transport, timeout_ms, start_wait_ms)) {
    return false;
  }
  std::array<uint8_t, Framing::kMaxAduSize> reply{};
  size_t size = 0;
  switch (core::ServeAdu<Framing>(server, model, unit_id, decoder.Frame(), reply, size, accept_any_unit)) {
    case core::ServeResult::kIgnored:
      return false;
    case core::ServeResult::kNoReply:
      return true;
    case core::ServeResult::kReply:
      break;
  }
  if (transport.Write(core::ByteView(reply.data(), size)) != static_cast<int>(size)) {
    return false;
  }
  (void)transport.Flush();  // the reply has been handed over; a flush failure does not undo the request
  return true;
}

/** @brief Send a request and wait for its outcome. */
template <typename Framing>
core::Status Exchange(core::ClientSession<Framing> &client, ByteTransport &transport, const core::Adu &request,
                      uint32_t timeout_ms) {
  std::array<uint8_t, Framing::kMaxAduSize> buffer{};
  const uint32_t start = NowMs();
  const size_t size = client.Begin(request, buffer, start, timeout_ms);
  if (size == 0) {
    return core::Status::kInvalidArgument;
  }
  if (transport.Write(core::ByteView(buffer.data(), size)) != static_cast<int>(size) || !transport.Flush()) {
    return core::Status::kTransportError;
  }
  core::Status status = client.GetStatus();
  while (status == core::Status::kPending) {
    // Once the time is up nothing more is read, and the client finds that out from the clock
    const uint32_t wait_ms = Remaining(start, timeout_ms);
    const size_t wanted = std::min(client.BytesWanted(), buffer.size());
    const int count = wait_ms == 0 ? 0 : transport.Read(core::ByteSpan(buffer.data(), wanted), wait_ms);
    if (count < 0) {
      return core::Status::kTransportError;
    }
    core::ByteView received(buffer.data(), static_cast<size_t>(count));
    status = client.Poll(received, NowMs());
  }
  return status;
}

}  // namespace supermb::detail
