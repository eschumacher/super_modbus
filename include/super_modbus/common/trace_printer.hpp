#pragma once

#include <chrono>
#include <cstdio>
#include "../core/trace.hpp"

namespace supermb {

/**
 * @brief Prints what a master or slave sends and receives, one line per frame:
 *
 *     supermb::TracePrinter printer(stderr);
 *     master.SetTrace(&supermb::TracePrinter::Trace, &printer);
 *
 *         0.000 TX 01 03 00 00 00 02 C4 0B
 *         0.004 RX 01 03 04 00 0A 00 0B 5A 3C
 *
 * The time is in seconds since the printer was made. Received bytes arrive in pieces and are added to their line as
 * they come; the line ends when something is sent, or with the printer. For Modbus ASCII, which is text already,
 * pass Format::kText.
 *
 * The printer has to outlive the tracing it is used for. One thread at a time, like the master or slave it prints.
 */
class TracePrinter {
 public:
  enum class Format { kHex, kText };

  explicit TracePrinter(std::FILE *file, Format format = Format::kHex)
      : file_(file),
        format_(format),
        start_(std::chrono::steady_clock::now()) {}
  ~TracePrinter() { EndLine(); }
  TracePrinter(const TracePrinter &) = delete;
  TracePrinter &operator=(const TracePrinter &) = delete;

  /** @brief The trace function: give it to SetTrace() with the printer's address as context. */
  static void Trace(void *printer, const core::TraceEvent &event) {
    static_cast<TracePrinter *>(printer)->Print(event);
  }

  void Print(const core::TraceEvent &event);

  /** @brief End the line being printed, if any, so that other output can follow. */
  void EndLine();

 private:
  std::FILE *file_;
  Format format_;
  std::chrono::steady_clock::time_point start_;
  bool receiving_{false};  // a line of received bytes is open
};

}  // namespace supermb
