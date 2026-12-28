#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include "super_modbus/core/event_client.hpp"
#include "super_modbus/core/server.hpp"
#include "super_modbus/blocking/byte_transport.hpp"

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
               const uint32_t *start_wait_ms = nullptr, const core::Tracer &tracer = core::Tracer()) {
  std::array<uint8_t, Framing::kMaxAduSize> buffer{};
  bool waiting_for_start = start_wait_ms != nullptr;
  bool found_nothing = false;              // the last thing the transport said was that nothing had arrived
  size_t late_budget = 2 * buffer.size();  // the most that is still read once the time is up
  uint32_t start = NowMs();
  while (!decoder.Failed()) {
    const uint32_t wait_ms = waiting_for_start ? *start_wait_ms : Remaining(start, timeout_ms);
    size_t wanted = std::min(decoder.BytesWanted(), buffer.size());
    const bool late = wait_ms == 0 && !waiting_for_start;
    if (late) {
      // The time is up. If the transport has not just been found empty, the rest of the frame may be waiting in it:
      // a busy machine can take the whole time between two reads, and that is no reason to drop a frame that has
      // arrived, and to leave half of it behind for the next call to stumble over. So take what is there, without
      // waiting. The amount is bounded, so a peer that never stops sending cannot hold the caller here.
      if (found_nothing || late_budget == 0) {
        break;
      }
      wanted = std::min(wanted, late_budget);
    }
    const int count = transport.Read(core::ByteSpan(buffer.data(), wanted), wait_ms);
    if (count < 0 || (count == 0 && waiting_for_start)) {
      return false;
    }
    found_nothing = count == 0;
    if (late) {
      late_budget -= static_cast<size_t>(count);
    }
    if (waiting_for_start) {
      waiting_for_start = false;
      start = NowMs();
    }
    core::ByteView received(buffer.data(), static_cast<size_t>(count));
    tracer.Received(received);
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
                uint32_t timeout_ms, bool accept_any_unit, const uint32_t *start_wait_ms,
                core::ServerCounters &counters, const core::Tracer &tracer) {
  typename Framing::Decoder decoder(core::Direction::kRequest, server.GetByteOrder());
  decoder.SetWideWrites(
      [](void *served, uint8_t /*unit_id*/, uint16_t address) {
        return static_cast<core::DataModel *>(served)->IsWideHoldingRegister(address);
      },
      &model);
  const bool found = ReadFrame<Framing>(decoder, transport, timeout_ms, start_wait_ms, tracer);
  counters.bad_frames += decoder.Errors();
  if (!found) {
    return false;
  }
  std::array<uint8_t, Framing::kMaxAduSize> reply{};
  size_t size = 0;
  switch (core::ServeAdu<Framing>(server, model, unit_id, decoder.Frame(), reply, size, accept_any_unit, &counters)) {
    case core::ServeResult::kIgnored:
    case core::ServeResult::kDeferred:  // only a request function defers, and a slave has none
      return false;
    case core::ServeResult::kNoReply:
      return true;
    case core::ServeResult::kReply:
      break;
  }
  tracer.Sent(core::ByteView(reply.data(), size));
  if (transport.Write(core::ByteView(reply.data(), size)) != static_cast<int>(size)) {
    return false;
  }
  (void)transport.Flush();  // the reply has been handed over; a flush failure does not undo the request
  return true;
}

/**
 * @brief Send a request and wait for how it ends.
 *
 * The client outlives the call: over TCP that keeps the stream in step when the response to a request that timed out
 * arrives during a later one (it is recognized by its transaction id and dropped).
 *
 * @return The reply; its views are valid until the client is used again
 */
template <typename Framing, size_t MaxPending>
core::Reply Exchange(core::Client<Framing, MaxPending> &client, ByteTransport &transport, const core::Request &request,
                     uint32_t timeout_ms) {
  std::array<uint8_t, Framing::kMaxAduSize> buffer{};
  core::Reply reply;
  client.SetTimeout(timeout_ms);
  const uint32_t started_ms = NowMs();
  const core::Started started = client.Start(request, buffer, started_ms);
  if (started.status != core::Status::kPending) {
    reply.status = started.status;
    return reply;
  }
  if (transport.Write(core::ByteView(buffer.data(), started.size)) != static_cast<int>(started.size) ||
      !transport.Flush()) {
    client.Abort(core::Status::kTransportError);
  }
  // Give the client what was received; true once the request has ended
  const auto ended = [&](int count, uint32_t now_ms) {
    if (count < 0) {
      client.Abort(core::Status::kTransportError);
      count = 0;
    }
    core::ByteView received(buffer.data(), static_cast<size_t>(count));
    if (!client.Poll(received, now_ms, reply)) {
      return false;
    }
    if (reply.status == core::Status::kFramingError) {
      // What arrived is not Modbus. Throw away what else has already arrived with it, so that the next request
      // starts on a clean stream. This is the only place input is discarded: a request that succeeds costs no
      // extra read. The amount is bounded, so a peer that never stops sending cannot hold the caller here.
      std::array<uint8_t, 256> discarded{};
      for (int i = 0; i < 16 && transport.Read(core::ByteSpan(discarded.data(), discarded.size()), 0) > 0; ++i) {
      }
      client.Reset();
    }
    return true;
  };
  bool found_nothing = false;  // the last thing the transport said was that nothing had arrived
  for (;;) {
    // Wait in the transport until bytes arrive or the request times out
    uint32_t wait_ms = kWaitForever;
    (void)client.NextTimeout(NowMs(), wait_ms);
    if (wait_ms != 0) {
      const size_t wanted = std::min(client.BytesWanted(), buffer.size());
      const int count = transport.Read(core::ByteSpan(buffer.data(), wanted), wait_ms);
      found_nothing = count == 0;
      // Bytes that have arrived are not held against the clock: the first part of a response says nothing about
      // the rest being late, which may be waiting in the transport. Whether the time is up is decided below, once
      // there is nothing left to wait for.
      if (ended(count, count > 0 ? started_ms : NowMs())) {
        return reply;
      }
      continue;
    }
    // Nothing to wait for. A request that is over already (a broadcast, an abort) is reported as it is.
    if (ended(0, started_ms)) {
      return reply;
    }
    // Otherwise the time is up. If the transport has not just been found empty, a response may be waiting in it:
    // writing the request can take the whole time (a long frame on a slow serial line, a busy machine), and that
    // is no reason to call a device silent whose answer has arrived. So take what is there, without waiting and
    // without the clock running on, before saying how the request ended. The amount is bounded, as above.
    for (size_t budget = found_nothing ? 0 : 2 * buffer.size(); budget > 0;) {
      const size_t wanted = std::min({client.BytesWanted(), buffer.size(), budget});
      const int count = transport.Read(core::ByteSpan(buffer.data(), wanted), 0);
      if (count == 0) {
        break;
      }
      if (ended(count, started_ms)) {
        return reply;
      }
      budget -= static_cast<size_t>(std::max(count, 1));
    }
    found_nothing = true;
    if (ended(0, NowMs())) {
      return reply;
    }
  }
}

}  // namespace supermb::detail
