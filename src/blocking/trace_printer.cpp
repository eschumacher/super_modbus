#include "super_modbus/blocking/trace_printer.hpp"
#include <cstdint>

namespace supermb {

void TracePrinter::EndLine() {
  if (receiving_) {
    receiving_ = false;
    (void)std::fputc('\n', file_);
    (void)std::fflush(file_);
  }
}

void TracePrinter::Print(const core::TraceEvent &event) {
  const bool sent = event.kind == core::TraceKind::kSent;
  if (sent || !receiving_) {
    EndLine();
    const auto elapsed = std::chrono::steady_clock::now() - start_;
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count();
    (void)std::fprintf(file_, "%7lld.%03d %s", static_cast<long long>(ms / 1000), static_cast<int>(ms % 1000),
                       sent ? "TX" : "RX");
    if (format_ == Format::kText) {
      (void)std::fputc(' ', file_);
    }
  }
  for (const uint8_t byte : event.bytes) {
    if (format_ == Format::kHex) {
      (void)std::fprintf(file_, " %02X", static_cast<unsigned>(byte));
    } else if (byte == '\r') {
      (void)std::fputs("\\r", file_);
    } else if (byte == '\n') {
      (void)std::fputs("\\n", file_);
    } else if (byte >= 0x20 && byte < 0x7F && byte != '\\') {
      (void)std::fputc(byte, file_);
    } else {
      (void)std::fprintf(file_, "\\x%02X", static_cast<unsigned>(byte));
    }
  }
  if (sent) {
    (void)std::fputc('\n', file_);
  } else {
    receiving_ = true;
  }
  (void)std::fflush(file_);
}

}  // namespace supermb
