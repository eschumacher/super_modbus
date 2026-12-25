#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <span>
#include <thread>
#include "core/client.hpp"
#include "core/server.hpp"
#include "transport/byte_reader.hpp"
#include "transport/byte_writer.hpp"

/**
 * @file blocking_io.hpp
 * @brief Internal: drives the I/O-free core from a ByteTransport. The only place that sleeps or reads a clock.
 */

namespace supermb::detail {

inline constexpr uint32_t kPollTimeoutMs = 100;

/** @brief Milliseconds from an arbitrary origin, wrapping at 32 bits as the core expects. */
inline uint32_t NowMs() {
  const auto now = std::chrono::steady_clock::now().time_since_epoch();
  return static_cast<uint32_t>(std::chrono::duration_cast<std::chrono::milliseconds>(now).count());
}

/**
 * @brief Read at most `wanted` bytes, sleeping briefly if there are none.
 *
 * Never asking for more than the current frame needs leaves any following frame in the transport, so decoders need not
 * outlive a call.
 *
 * @return false if the transport failed or, for connection-oriented framings, was closed by the peer
 */
template <typename Framing>
bool ReadChunk(ByteReader &transport, size_t wanted, std::span<uint8_t> buffer, core::ByteView &received) {
  constexpr bool kIsConnection = Framing::kHasTransactionId;
  received = core::ByteView();
  int count = 0;
  // Serial transports are read unconditionally; sockets may block, so they are only read when readable
  if (!kIsConnection || transport.HasData()) {
    count = transport.Read(buffer.first(std::min(wanted, buffer.size())));
    if (count < 0 || (count == 0 && kIsConnection)) {
      return false;
    }
  }
  if (count == 0) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  received = core::ByteView(buffer.data(), static_cast<size_t>(count));
  return true;
}

/** @brief Read one frame into `decoder`. @return false on timeout (0 = wait forever), failure or invalid stream */
template <typename Framing>
bool ReadFrame(typename Framing::Decoder &decoder, ByteReader &transport, uint32_t timeout_ms) {
  const uint32_t start = NowMs();
  std::array<uint8_t, Framing::kMaxAduSize> buffer{};
  while (!decoder.Failed() && (timeout_ms == 0 || NowMs() - start < timeout_ms)) {
    core::ByteView received;
    if (!ReadChunk<Framing>(transport, decoder.BytesWanted(), buffer, received)) {
      return false;
    }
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
                uint32_t timeout_ms, bool accept_any_unit = false) {
  typename Framing::Decoder decoder(core::Direction::kRequest, server.GetByteOrder());
  if (!ReadFrame<Framing>(decoder, transport, timeout_ms)) {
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
  if (transport.Write(std::span<const uint8_t>(reply.data(), size)) != static_cast<int>(size)) {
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
  const size_t size = client.Begin(request, buffer, NowMs(), timeout_ms);
  if (size == 0) {
    return core::Status::kInvalidArgument;
  }
  if (transport.Write(std::span<const uint8_t>(buffer.data(), size)) != static_cast<int>(size) || !transport.Flush()) {
    return core::Status::kTransportError;
  }
  core::Status status = client.GetStatus();
  while (status == core::Status::kPending) {
    core::ByteView received;
    if (!ReadChunk<Framing>(transport, client.BytesWanted(), buffer, received)) {
      return core::Status::kTransportError;
    }
    status = client.Poll(received, NowMs());
  }
  return status;
}

}  // namespace supermb::detail
