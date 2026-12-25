#pragma once

#include <cstdint>
#include <initializer_list>
#include <optional>
#include <tuple>
#include <vector>
#include "address_span.hpp"
#include "function_code.hpp"
#include "wire_format_options.hpp"
#include "../core/span.hpp"

namespace supermb {

/**
 * @brief Function code and data of a request: everything that does not depend on the transport.
 *
 * RtuRequest and TcpRequest add the addressing of their framing.
 */
class ModbusRequest {
 public:
  [[nodiscard]] FunctionCode GetFunctionCode() const { return function_code_; }
  [[nodiscard]] const std::vector<uint8_t> &GetData() const { return data_; }
  [[nodiscard]] std::optional<AddressSpan> GetAddressSpan() const;
  [[nodiscard]] ByteOrder GetByteOrder() const noexcept { return byte_order_; }

  /** @brief Function code followed by the data. */
  [[nodiscard]] std::vector<uint8_t> ToPdu() const;

  bool SetAddressSpan(AddressSpan address_span);
  bool SetWriteSingleRegisterData(uint16_t register_address, uint16_t register_value);
  bool SetWriteSingleCoilData(uint16_t coil_address, bool coil_value);
  bool SetWriteMultipleRegistersData(uint16_t start_address, uint16_t count, core::Span<const uint16_t> values);
  bool SetWriteMultipleCoilsData(uint16_t start_address, uint16_t count, core::Span<const bool> values);
  bool SetDiagnosticsData(uint16_t sub_function_code, core::Span<const uint8_t> data);
  bool SetMaskWriteRegisterData(uint16_t address, uint16_t and_mask, uint16_t or_mask);
  bool SetReadWriteMultipleRegistersData(uint16_t read_start, uint16_t read_count, uint16_t write_start,
                                         uint16_t write_count, core::Span<const uint16_t> write_values);
  bool SetReadFIFOQueueData(uint16_t fifo_address);
  bool SetReadFileRecordData(core::Span<const std::tuple<uint16_t, uint16_t, uint16_t>> file_records);
  bool SetWriteFileRecordData(core::Span<const std::tuple<uint16_t, uint16_t, std::vector<uint16_t>>> file_records);
  void SetRawData(const std::vector<uint8_t> &data) { data_ = data; }
  void SetRawData(std::initializer_list<uint8_t> data) { data_ = data; }
  void SetRawData(core::Span<const uint8_t> data) { data_.assign(data.begin(), data.end()); }

 protected:
  ModbusRequest(FunctionCode function_code, ByteOrder byte_order)
      : function_code_(function_code),
        byte_order_(byte_order) {}
  ModbusRequest(const ModbusRequest &) = default;
  ModbusRequest(ModbusRequest &&) = default;
  ModbusRequest &operator=(const ModbusRequest &) = default;
  ModbusRequest &operator=(ModbusRequest &&) = default;
  ~ModbusRequest() = default;

 private:
  FunctionCode function_code_;
  ByteOrder byte_order_;
  std::vector<uint8_t> data_{};
};

}  // namespace supermb
