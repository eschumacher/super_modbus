#pragma once

#include <stddef.h>
#include <stdint.h>
#include "span.hpp"

/**
 * @file trace.hpp
 * @brief Looking at a link that misbehaves: the bytes that go out and come in, and counts of what went wrong.
 *
 * Both are off the path of a request unless used: a trace costs one comparison per call when no function is set, and
 * a counter one addition.
 */

namespace supermb {
namespace core {

/** @brief Which way the bytes of a TraceEvent went. */
enum class TraceKind : uint8_t {
  kSent,    /**< A complete frame, as it was encoded for sending */
  kReceived /**< Bytes as they were received: any number, whole frames or pieces, noise included */
};

/** @brief What a trace function is told. */
struct TraceEvent {
  TraceKind kind;
  ByteView bytes; /**< Valid during the call only */
};

/**
 * @brief Called for every frame sent and all bytes received; `context` is what was given with the function.
 *
 * It runs inside the call that sent or received the bytes, so it should not take long, and it must not call the
 * client or server it is tracing.
 */
typedef void (*TraceFunction)(void *context, const TraceEvent &event);

/** @brief A trace function and its context; does nothing until one is set. */
class Tracer {
 public:
  Tracer()
      : function_(nullptr),
        context_(nullptr) {}

  void Set(TraceFunction function, void *context) {
    function_ = function;
    context_ = context;
  }

  void Sent(ByteView bytes) const { Emit(TraceKind::kSent, bytes); }
  void Received(ByteView bytes) const { Emit(TraceKind::kReceived, bytes); }

 private:
  void Emit(TraceKind kind, ByteView bytes) const {
    if (function_ != nullptr && !bytes.empty()) {
      const TraceEvent event = {kind, bytes};
      function_(context_, event);
    }
  }

  TraceFunction function_;
  void *context_;
};

/**
 * @brief What a client has seen since it was made or its counters were reset. Counters wrap at 32 bits.
 *
 * Every request that was started ends in exactly one of `ok`, `exceptions`, `timeouts`, `malformed`,
 * `framing_errors` and `aborted`, unless the client was Reset() with requests outstanding.
 */
struct ClientCounters {
  uint32_t requests;          /**< Started */
  uint32_t ok;                /**< Answered as asked; broadcasts, which nobody answers, count here too */
  uint32_t exceptions;        /**< Answered with a Modbus exception */
  uint32_t timeouts;          /**< Not answered in time */
  uint32_t malformed;         /**< Answered with a well-framed response that does not fit the request */
  uint32_t framing_errors;    /**< Ended because the byte stream was not Modbus (TCP) */
  uint32_t aborted;           /**< Ended by Abort(): a lost connection, a write that failed */
  uint32_t unexpected_frames; /**< Valid frames that answered nothing outstanding: late responses, other devices */
  uint32_t bad_frames;        /**< Times received bytes were dropped as no valid frame: failed checksums, noise */
};

/**
 * @brief What a server has seen since it was made or its counters were reset. Counters wrap at 32 bits.
 *
 * On a serial line shared with other slaves, their responses arrive here too. A slave cannot tell them from noise,
 * so they count as `bad_frames`; a rising count there means a bad line only on a line with one slave.
 */
struct ServerCounters {
  uint32_t requests;   /**< Executed or refused: addressed to a unit here, or broadcast writes */
  uint32_t replies;    /**< Sent, exceptions included, and those given later to requests that were put off */
  uint32_t exceptions; /**< Requests that were answered with a Modbus exception */
  uint32_t broadcasts; /**< Executed without a reply */
  uint32_t ignored;    /**< Valid frames for units that are not here, and broadcasts that are not writes */
  uint32_t deferred;   /**< Put off by the request function, to be answered later; not among `requests` */
  uint32_t bad_frames; /**< Times received bytes were dropped as no valid frame: failed checksums, noise */
};

}  // namespace core
}  // namespace supermb
