#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>
#include "../core/client.hpp"
#include "../transport/byte_reader.hpp"
#include "../transport/byte_writer.hpp"
#include "exception_code.hpp"
#include "function_code.hpp"
#include "wire_format_options.hpp"

namespace supermb {

/** @brief Hash for (file_number, record_number) keys. */
struct PairU16Hasher {
  size_t operator()(const std::pair<uint16_t, uint16_t> &p) const noexcept {
    return std::hash<uint32_t>{}((static_cast<uint32_t>(p.first) << 16) | p.second);
  }
};

/** @brief (file_number, record_number) -> record data */
using FileRecordMap = std::unordered_map<std::pair<uint16_t, uint16_t>, std::vector<uint16_t>, PairU16Hasher>;

/**
 * @brief The Modbus operations offered by RtuMaster, TcpMaster and AsciiMaster, identical on every transport.
 *
 * Calls block until a response arrives or the timeout passes (one second unless changed with SetTimeout()). When one
 * fails, GetLastStatus() says why. For non-blocking use, see core::ClientSession.
 */
class MasterBase {
 public:
  /** @brief Outcome of the most recent request: timeout, device exception, malformed response, ... */
  [[nodiscard]] core::Status GetLastStatus() const noexcept { return last_status_; }
  /** @brief The device's exception code if GetLastStatus() is kException, otherwise ExceptionCode::kNone. */
  [[nodiscard]] ExceptionCode GetLastException() const noexcept { return last_exception_; }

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

  /**
   * @brief Read holding registers from a slave
   * @param unit_id Target slave (unit) ID
   * @param start_address Starting register address
   * @param count Number of registers to read
   * @return Vector of register values, or empty if error
   */
  [[nodiscard]] std::optional<std::vector<uint16_t>> ReadHoldingRegisters(uint8_t unit_id, uint16_t start_address,
                                                                          uint16_t count);

  /**
   * @brief Read 32-bit floats from holding registers (Enron-style; two registers per float).
   * @param unit_id Target slave (unit) ID
   * @param start_address Starting register address
   * @param count Number of floats to read (if float_count_semantics is CountIsFloatCount) or number of registers (if
   * CountIsRegisterCount)
   * @return Vector of float values, or empty if error
   */
  [[nodiscard]] std::optional<std::vector<float>> ReadFloats(uint8_t unit_id, uint16_t start_address, uint16_t count);

  /**
   * @brief Write 32-bit floats to holding registers (two registers per float).
   * @param unit_id Target slave (unit) ID
   * @param start_address Starting register address
   * @param values Float values to write
   * @return true on success, false on error
   */
  [[nodiscard]] bool WriteFloats(uint8_t unit_id, uint16_t start_address, std::span<const float> values);

  /**
   * @brief Read input registers from a slave
   * @param unit_id Target slave (unit) ID
   * @param start_address Starting register address
   * @param count Number of registers to read
   * @return Vector of register values, or empty if error
   */
  [[nodiscard]] std::optional<std::vector<uint16_t>> ReadInputRegisters(uint8_t unit_id, uint16_t start_address,
                                                                        uint16_t count);

  /**
   * @brief Write a single holding register
   * @param unit_id Target slave (unit) ID
   * @param address Register address
   * @param value Register value to write
   * @return true on success, false on error
   */
  [[nodiscard]] bool WriteSingleRegister(uint8_t unit_id, uint16_t address, uint16_t value);

  /**
   * @brief Read coils from a slave
   * @param unit_id Target slave (unit) ID
   * @param start_address Starting coil address
   * @param count Number of coils to read
   * @return Vector of coil values, or empty if error
   */
  [[nodiscard]] std::optional<std::vector<bool>> ReadCoils(uint8_t unit_id, uint16_t start_address, uint16_t count);

  /**
   * @brief Read discrete inputs from a slave
   * @param unit_id Target slave (unit) ID
   * @param start_address Starting discrete input address
   * @param count Number of discrete inputs to read
   * @return Vector of discrete input values, or empty if error
   */
  [[nodiscard]] std::optional<std::vector<bool>> ReadDiscreteInputs(uint8_t unit_id, uint16_t start_address,
                                                                    uint16_t count);

  /**
   * @brief Write a single coil
   * @param unit_id Target slave (unit) ID
   * @param address Coil address
   * @param value Coil value to write (true = ON, false = OFF)
   * @return true on success, false on error
   */
  [[nodiscard]] bool WriteSingleCoil(uint8_t unit_id, uint16_t address, bool value);

  /**
   * @brief Write multiple holding registers
   * @param unit_id Target slave (unit) ID
   * @param start_address Starting register address
   * @param values Register values to write
   * @return true on success, false on error
   */
  [[nodiscard]] bool WriteMultipleRegisters(uint8_t unit_id, uint16_t start_address, std::span<const uint16_t> values);

  /**
   * @brief Write multiple coils
   * @param unit_id Target slave (unit) ID
   * @param start_address Starting coil address
   * @param values Coil values to write
   * @return true on success, false on error
   */
  [[nodiscard]] bool WriteMultipleCoils(uint8_t unit_id, uint16_t start_address, std::span<const bool> values);

  /**
   * @brief Read exception status (FC 7)
   * @param unit_id Target slave (unit) ID
   * @return Exception status byte, or empty if error
   */
  [[nodiscard]] std::optional<uint8_t> ReadExceptionStatus(uint8_t unit_id);

  /**
   * @brief Diagnostics (FC 8)
   * @param unit_id Target slave (unit) ID
   * @param sub_function_code Sub-function code
   * @param data Diagnostic data
   * @return Response data, or empty if error
   */
  [[nodiscard]] std::optional<std::vector<uint8_t>> Diagnostics(uint8_t unit_id, uint16_t sub_function_code,
                                                                std::span<const uint8_t> data);

  /**
   * @brief Get communication event counter (FC 11)
   * @param unit_id Target slave (unit) ID
   * @return Pair of (status, event_count), or empty if error
   */
  [[nodiscard]] std::optional<std::pair<uint8_t, uint16_t>> GetComEventCounter(uint8_t unit_id);

  /**
   * @brief Get communication event log (FC 12)
   * @param unit_id Target slave (unit) ID
   * @return Event log data, or empty if error
   */
  [[nodiscard]] std::optional<std::vector<uint8_t>> GetComEventLog(uint8_t unit_id);

  /**
   * @brief Report slave ID (FC 17)
   * @param unit_id Target slave (unit) ID
   * @return Slave ID info, or empty if error
   */
  [[nodiscard]] std::optional<std::vector<uint8_t>> ReportSlaveID(uint8_t unit_id);

  /**
   * @brief Mask write register (FC 22)
   * @param unit_id Target slave (unit) ID
   * @param address Register address
   * @param and_mask AND mask
   * @param or_mask OR mask
   * @return true on success, false on error
   */
  [[nodiscard]] bool MaskWriteRegister(uint8_t unit_id, uint16_t address, uint16_t and_mask, uint16_t or_mask);

  /**
   * @brief Read/Write multiple registers (FC 23)
   * @param unit_id Target slave (unit) ID
   * @param read_start Starting address for read
   * @param read_count Number of registers to read
   * @param write_start Starting address for write
   * @param write_values Values to write
   * @return Read register values, or empty if error
   */
  [[nodiscard]] std::optional<std::vector<uint16_t>> ReadWriteMultipleRegisters(uint8_t unit_id, uint16_t read_start,
                                                                                uint16_t read_count,
                                                                                uint16_t write_start,
                                                                                std::span<const uint16_t> write_values);

  /**
   * @brief Read FIFO queue (FC 24)
   * @param unit_id Target slave (unit) ID
   * @param fifo_address FIFO address
   * @return FIFO data, or empty if error
   */
  [[nodiscard]] std::optional<std::vector<uint16_t>> ReadFIFOQueue(uint8_t unit_id, uint16_t fifo_address);

  /**
   * @brief Read file record (FC 20)
   * @param unit_id Target slave (unit) ID
   * @param file_records Vector of (file_number, record_number, record_length) tuples
   * @return Map of (file_number, record_number) -> record_data, or empty if error
   */
  [[nodiscard]] std::optional<FileRecordMap> ReadFileRecord(
      uint8_t unit_id, std::span<const std::tuple<uint16_t, uint16_t, uint16_t>> file_records);

  /**
   * @brief Write file record (FC 21)
   * @param unit_id Target slave (unit) ID
   * @param file_records Vector of (file_number, record_number, record_data) tuples
   * @return true on success, false on error
   */
  [[nodiscard]] bool WriteFileRecord(
      uint8_t unit_id, std::span<const std::tuple<uint16_t, uint16_t, std::vector<uint16_t>>> file_records);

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
   * @brief Send a request PDU and wait for the matching response, recording the outcome for GetLastStatus().
   * @param response Set to the response PDU on kOk and kException; valid until the next request
   */
  core::Status Transact(uint8_t unit_id, core::ByteView request, core::ByteView &response);
  /** @brief The same, with a timeout other than GetTimeout(). */
  core::Status Transact(uint8_t unit_id, core::ByteView request, core::ByteView &response, uint32_t timeout_ms);

  /** @brief Set what GetLastStatus() and GetLastException() report. */
  void RecordOutcome(core::Status status, ExceptionCode exception) noexcept {
    last_status_ = status;
    last_exception_ = exception;
  }

  /** @brief Framing-specific part of Transact(). */
  virtual core::Status Exchange(uint8_t unit_id, core::ByteView request, core::ByteView &response,
                                ExceptionCode &exception, uint32_t timeout_ms) = 0;

  ByteTransport &transport_;
  WireFormatOptions options_;

 private:
  /** @brief Record the result of interpreting a response. @return true if it was kOk */
  bool Finish(core::Status status);
  std::optional<std::vector<uint16_t>> ReadRegisters(FunctionCode function_code, uint8_t unit_id,
                                                     uint16_t start_address, uint16_t count);
  std::optional<std::vector<bool>> ReadBits(FunctionCode function_code, uint8_t unit_id, uint16_t start_address,
                                            uint16_t count);
  bool Write(uint8_t unit_id, core::ByteView request);
  bool IsInFloatRange(uint16_t start_address, size_t register_count) const;

  uint32_t timeout_ms_{1000};
  unsigned retries_{0};
  core::Status last_status_{core::Status::kOk};
  ExceptionCode last_exception_{ExceptionCode::kNone};
};

}  // namespace supermb
