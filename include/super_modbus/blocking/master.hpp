#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>
#include "../core/event_client.hpp"
#include "../core/framing.hpp"
#include "../core/span.hpp"
#include "byte_transport.hpp"
#include "../core/exception_code.hpp"
#include "../core/function_code.hpp"
#include "result.hpp"
#include "wire_format_options.hpp"

namespace supermb {

/**
 * @brief Hash function for std::pair<uint16_t, uint16_t> (used for file record maps).
 */
struct PairU16Hasher {
  size_t operator()(const std::pair<uint16_t, uint16_t> &p) const noexcept {
    return std::hash<uint32_t>{}((static_cast<uint32_t>(p.first) << 16) | p.second);
  }
};

/** @brief Map of (file_number, record_number) to record data. */
using FileRecordMap = std::unordered_map<std::pair<uint16_t, uint16_t>, std::vector<uint16_t>, PairU16Hasher>;

/** @brief What a device says about itself (function code 43/14). */
struct DeviceIdentification {
  /** @brief 1: the device has only the basic objects (0 to 2); 2: also regular ones (3 to 6); 3: also its own. */
  uint8_t conformity_level{0};
  /** @brief Whether the device also answers requests for a single object. */
  bool individual_access{false};
  /** @brief The objects by number: 0 vendor name, 1 product code, 2 revision, ... (core::device_id names them). */
  std::map<uint8_t, std::string> objects;

  friend bool operator==(const DeviceIdentification &a, const DeviceIdentification &b) {
    return a.conformity_level == b.conformity_level && a.individual_access == b.individual_access &&
           a.objects == b.objects;
  }
  friend bool operator!=(const DeviceIdentification &a, const DeviceIdentification &b) { return !(a == b); }

  /** @brief An object's value, or nothing if the device did not send that object. */
  [[nodiscard]] std::string Get(uint8_t object_id) const {
    const auto found = objects.find(object_id);
    return found == objects.end() ? std::string() : found->second;
  }
};

/**
 * @brief The Modbus operations offered by RtuMaster, AsciiMaster and TcpMaster, identical on every transport.
 *
 * A call sends its request, waits in the transport for the response, and returns a Result: the value, or the reason
 * there is none (timeout, the device's exception code, transport failure, ...). It waits for at most the timeout
 * (one second unless changed with SetTimeout()), and returns as soon as the response has arrived.
 *
 * To issue requests without blocking, or several at once over TCP, use core::Client instead.
 *
 * **Threads.** A master is not synchronized. Use it from one thread at a time: requests on one connection are
 * strictly one after the other anyway. Different masters, on different transports, are independent of each other.
 */
class MasterBase {
 public:
  /** @brief How long each request waits for its response, in milliseconds. 0 waits forever. Default: 1000. */
  void SetTimeout(uint32_t timeout_ms) noexcept { timeout_ms_ = timeout_ms; }
  [[nodiscard]] uint32_t GetTimeout() const noexcept { return timeout_ms_; }

  /**
   * @brief How many more times to send a request that got no (or a garbled) response. Default: 0.
   *
   * Writes are repeated too. That is safe for all the operations here, which set values rather than change them
   * relative to their current state, but the device may execute a write twice if only its response was lost.
   */
  void SetRetries(unsigned retries) noexcept { retries_ = retries; }
  [[nodiscard]] unsigned GetRetries() const noexcept { return retries_; }

  /** @brief Read `count` holding registers (function code 3). */
  Result<std::vector<uint16_t>> ReadHoldingRegisters(uint8_t unit_id, uint16_t start_address, uint16_t count);
  /** @brief Read `count` input registers (function code 4). */
  Result<std::vector<uint16_t>> ReadInputRegisters(uint8_t unit_id, uint16_t start_address, uint16_t count);
  /** @brief Read `count` coils (function code 1). */
  Result<std::vector<bool>> ReadCoils(uint8_t unit_id, uint16_t start_address, uint16_t count);
  /** @brief Read `count` discrete inputs (function code 2). */
  Result<std::vector<bool>> ReadDiscreteInputs(uint8_t unit_id, uint16_t start_address, uint16_t count);

  /** @brief Write one holding register (function code 6). */
  Result<void> WriteSingleRegister(uint8_t unit_id, uint16_t address, uint16_t value);
  /** @brief Write one coil (function code 5). */
  Result<void> WriteSingleCoil(uint8_t unit_id, uint16_t address, bool value);
  /** @brief Write holding registers (function code 16). */
  Result<void> WriteMultipleRegisters(uint8_t unit_id, uint16_t start_address, core::Span<const uint16_t> values);
  /** @brief Write coils (function code 15). */
  Result<void> WriteMultipleCoils(uint8_t unit_id, uint16_t start_address, core::Span<const bool> values);
  /** @brief Set a holding register to (value AND and_mask) OR (or_mask AND NOT and_mask) (function code 22). */
  Result<void> MaskWriteRegister(uint8_t unit_id, uint16_t address, uint16_t and_mask, uint16_t or_mask);
  /** @brief Write holding registers, then read holding registers, in one request (function code 23). */
  Result<std::vector<uint16_t>> ReadWriteMultipleRegisters(uint8_t unit_id, uint16_t read_start, uint16_t read_count,
                                                           uint16_t write_start,
                                                           core::Span<const uint16_t> write_values);

  /**
   * @brief Read 32-bit floats from holding registers, two registers per float.
   *
   * For a device that keeps a whole float at each address, as in Enron Modbus, use ReadWideFloats().
   *
   * @param count Number of floats, or number of registers if WireFormatOptions::float_count_semantics is
   *        CountIsRegisterCount
   */
  Result<std::vector<float>> ReadFloats(uint8_t unit_id, uint16_t start_address, uint16_t count);
  /** @brief Write 32-bit floats to holding registers, two registers per float. */
  Result<void> WriteFloats(uint8_t unit_id, uint16_t start_address, core::Span<const float> values);

  // Wide registers: 32 bits at each address, as in Enron (Daniel) Modbus, where 5001 to 5999 are integers and 7001 to
  // 7999 floats. `count` is the number of values, which is what goes into the request; the word order is that of the
  // options. The addresses are sent as they are given: register 7001 is address 7001.

  /** @brief Read up to 62 wide holding registers (function code 3). */
  Result<std::vector<uint32_t>> ReadWideHoldingRegisters(uint8_t unit_id, uint16_t start_address, uint16_t count);
  /** @brief Read up to 62 wide input registers (function code 4). */
  Result<std::vector<uint32_t>> ReadWideInputRegisters(uint8_t unit_id, uint16_t start_address, uint16_t count);
  /** @brief Write one wide register (function code 6, with four bytes of data). */
  Result<void> WriteSingleWideRegister(uint8_t unit_id, uint16_t address, uint32_t value);
  /** @brief Write up to 61 wide registers (function code 16). */
  Result<void> WriteMultipleWideRegisters(uint8_t unit_id, uint16_t start_address, core::Span<const uint32_t> values);
  /** @brief Read up to 62 floats from wide holding registers (function code 3), one address per float. */
  Result<std::vector<float>> ReadWideFloats(uint8_t unit_id, uint16_t start_address, uint16_t count);
  /** @brief Write one float to a wide register (function code 6). */
  Result<void> WriteSingleWideFloat(uint8_t unit_id, uint16_t address, float value);
  /** @brief Write up to 61 floats to wide registers (function code 16), one address per float. */
  Result<void> WriteMultipleWideFloats(uint8_t unit_id, uint16_t start_address, core::Span<const float> values);

  /** @brief Read the eight exception status outputs (function code 7). */
  Result<uint8_t> ReadExceptionStatus(uint8_t unit_id);
  /**
   * @brief Run a diagnostic (function code 8).
   * @return The data field of the response, which for most sub-functions repeats `data`
   */
  Result<std::vector<uint8_t>> Diagnostics(uint8_t unit_id, uint16_t sub_function_code, core::Span<const uint8_t> data);
  /** @brief Read the status (0xFF = busy, 0x00 = ready) and the event counter (function code 11). */
  Result<std::pair<uint8_t, uint16_t>> GetComEventCounter(uint8_t unit_id);
  /** @brief Read the event log (function code 12): status, event count and message count, then the events. */
  Result<std::vector<uint8_t>> GetComEventLog(uint8_t unit_id);
  /** @brief Read the device's identification (function code 17): its id, its run indicator, and more if it has. */
  Result<std::vector<uint8_t>> ReportSlaveID(uint8_t unit_id);
  /**
   * @brief Read what the device says about itself (function code 43, MEI type 14).
   *
   * Asks again for as long as the device says that more follows, so the result holds every object of the category.
   *
   * @param code kBasic for vendor name, product code and revision; kRegular for those and the optional objects
   *        (URL, product name, model name, application name); kExtended for those and the vendor's own
   */
  Result<DeviceIdentification> ReadDeviceIdentification(uint8_t unit_id,
                                                        core::DeviceIdCode code = core::DeviceIdCode::kBasic);
  /** @brief Read one object of the device identification, such as core::device_id::kProductCode. */
  Result<std::string> ReadDeviceIdentificationObject(uint8_t unit_id, uint8_t object_id);
  /** @brief Read a FIFO queue of registers (function code 24). */
  Result<std::vector<uint16_t>> ReadFIFOQueue(uint8_t unit_id, uint16_t fifo_address);
  /**
   * @brief Read file records (function code 20).
   * @param file_records For each record: file number, record number, number of registers
   * @return The registers of each record, by (file number, record number)
   */
  Result<FileRecordMap> ReadFileRecord(uint8_t unit_id,
                                       core::Span<const std::tuple<uint16_t, uint16_t, uint16_t>> file_records);
  /**
   * @brief Write file records (function code 21).
   * @param file_records For each record: file number, record number, registers
   */
  Result<void> WriteFileRecord(uint8_t unit_id,
                               core::Span<const std::tuple<uint16_t, uint16_t, std::vector<uint16_t>>> file_records);

  /**
   * @brief Send any request and return the response PDU (function code, then data).
   *
   * For requests the calls above do not offer, such as a vendor's own function code:
   * `master.Execute(core::Request::Pdu(unit_id, pdu))`. The response is checked as the request's ReplyKind says; with
   * the default, kAny, it only has to carry the request's function code.
   *
   * @return The response PDU; empty for a broadcast, which is not answered
   */
  Result<std::vector<uint8_t>> Execute(const core::Request &request);

  /**
   * @brief Have `function` told every request frame that is sent and all bytes that are received:
   *        `master.SetTrace(&TracePrinter::Trace, &printer)` prints them. A null function turns tracing off.
   */
  virtual void SetTrace(core::TraceFunction function, void *context = nullptr) = 0;

  /**
   * @brief How the requests so far have ended, and what else has been received. A request that is retried counts
   *        once for every time it was sent.
   */
  [[nodiscard]] virtual core::ClientCounters Counters() const = 0;
  virtual void ResetCounters() = 0;

 protected:
  MasterBase(ByteTransport &transport, const WireFormatOptions &options)
      : transport_(transport),
        options_(options) {}
  MasterBase(const MasterBase &) = default;
  MasterBase(MasterBase &&) = default;
  MasterBase &operator=(const MasterBase &) = delete;
  MasterBase &operator=(MasterBase &&) = delete;
  ~MasterBase() = default;

  /**
   * @brief Send one request and wait for how it ends.
   * @return The reply; its views are valid until the next call
   */
  virtual core::Reply Exchange(const core::Request &request, uint32_t timeout_ms) = 0;

  ByteTransport &transport_;
  WireFormatOptions options_;

 private:
  core::Reply Run(const core::Request &request);
  [[nodiscard]] bool IsInFloatRange(uint16_t start_address, size_t register_count) const;

  uint32_t timeout_ms_{1000};
  unsigned retries_{0};
};

/**
 * @brief A Modbus master (client) for one way of framing: see RtuMaster, AsciiMaster and TcpMaster.
 *
 * The transport is yours and has to outlive the master. RtuMaster over a TCP transport is RTU over TCP; TcpMaster
 * over a UDP transport is Modbus UDP.
 */
template <typename Framing>
class BasicMaster final : public MasterBase {
 public:
  explicit BasicMaster(ByteTransport &transport, WireFormatOptions options = {})
      : MasterBase(transport, options),
        client_(options.byte_order) {}

  void SetTrace(core::TraceFunction function, void *context = nullptr) override { client_.SetTrace(function, context); }
  [[nodiscard]] core::ClientCounters Counters() const override { return client_.Counters(); }
  void ResetCounters() override { client_.ResetCounters(); }

 private:
  core::Reply Exchange(const core::Request &request, uint32_t timeout_ms) override;

  core::Client<Framing, 1> client_;
};

extern template class BasicMaster<core::RtuFraming>;
extern template class BasicMaster<core::AsciiFraming>;
extern template class BasicMaster<core::MbapFraming>;

/**
 * @brief Modbus RTU master (client): binary frames with a CRC, for serial lines.
 *
 * The operations are those of MasterBase: `master.ReadHoldingRegisters(unit_id, address, count)` and so on.
 */
using RtuMaster = BasicMaster<core::RtuFraming>;

/** @brief Modbus ASCII master (client): frames of hexadecimal text with an LRC, for serial lines. */
using AsciiMaster = BasicMaster<core::AsciiFraming>;

/** @brief Modbus TCP master (client); over a datagram transport, Modbus UDP. */
using TcpMaster = BasicMaster<core::MbapFraming>;

}  // namespace supermb
