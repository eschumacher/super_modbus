#include <chrono>
#include <thread>
#include "super_modbus/blocking/byte_transport.hpp"

namespace supermb {

int PollingTransport::Read(core::ByteSpan buffer, uint32_t timeout_ms) {
  const auto start = std::chrono::steady_clock::now();
  for (;;) {
    const int count = ReadAvailable(buffer);
    if (count != 0 || timeout_ms == 0) {
      return count;
    }
    if (timeout_ms != kWaitForever &&
        std::chrono::steady_clock::now() - start >= std::chrono::milliseconds(timeout_ms)) {
      return 0;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
}

}  // namespace supermb
