#pragma once

#include <cstdint>
#include <optional>
#include <vector>
#include "../core/server.hpp"
#include "address_span.hpp"
#include "register_bank.hpp"
#include "wire_format_options.hpp"
#include "../core/span.hpp"

namespace supermb {

/**
 * @brief Everything RtuSlave, TcpSlave and AsciiSlave have in common: an address, a RegisterBank and a core::Server.
 *
 * To serve your application's own data instead of a RegisterBank, implement core::DataModel and use
 * core::ServerSession.
 */
class SlaveBase {
 public:
  [[nodiscard]] uint8_t GetId() const noexcept { return id_; }
  void SetId(uint8_t id) noexcept {
    id_ = id;
    bank_.SetServerId(id);
  }
  [[nodiscard]] ByteOrder GetByteOrder() const noexcept { return server_.GetByteOrder(); }

  void AddHoldingRegisters(AddressSpan span) { bank_.HoldingRegisters().AddAddressSpan(span); }
  void AddInputRegisters(AddressSpan span) { bank_.InputRegisters().AddAddressSpan(span); }
  void AddCoils(AddressSpan span) { bank_.Coils().AddAddressSpan(span); }
  void AddDiscreteInputs(AddressSpan span) { bank_.DiscreteInputs().AddAddressSpan(span); }

  // Application access to the values. Setters return false, and getters nothing, for addresses that were not added.
  bool SetHoldingRegister(uint16_t address, uint16_t value) { return bank_.HoldingRegisters().Set(address, value); }
  bool SetInputRegister(uint16_t address, uint16_t value) { return bank_.InputRegisters().Set(address, value); }
  bool SetCoil(uint16_t address, bool value) { return bank_.Coils().Set(address, value); }
  bool SetDiscreteInput(uint16_t address, bool value) { return bank_.DiscreteInputs().Set(address, value); }
  [[nodiscard]] std::optional<uint16_t> GetHoldingRegister(uint16_t address) {
    return bank_.HoldingRegisters()[address];
  }
  [[nodiscard]] std::optional<bool> GetCoil(uint16_t address) { return bank_.Coils()[address]; }

  /**
   * @brief Add a float range: holding registers [start_register, start_register + register_count) store 32-bit floats.
   * Each float uses two registers. register_count must be even.
   */
  void AddFloatRange(uint16_t start_register, uint16_t register_count) {
    bank_.AddFloatRange(start_register, register_count);
  }

  /**
   * @brief Set one float value in the float range (float_index is 0-based within the range).
   */
  bool SetFloat(size_t float_index, float value) { return bank_.SetFloat(float_index, value); }

  /**
   * @brief Set FIFO queue data at specified address
   * @param fifo_address FIFO address
   * @param queue_data Queue data (vector of register values; at most 31 can be read over Modbus)
   */
  void SetFIFOQueue(uint16_t fifo_address, const std::vector<uint16_t> &queue_data) {
    bank_.SetFifo(fifo_address, queue_data);
  }

 protected:
  SlaveBase(uint8_t id, const WireFormatOptions &options)
      : id_(id),
        bank_(id, options.word_order),
        server_(options.byte_order) {}
  SlaveBase(const SlaveBase &) = default;
  SlaveBase(SlaveBase &&) = default;
  SlaveBase &operator=(const SlaveBase &) = default;
  SlaveBase &operator=(SlaveBase &&) = default;
  ~SlaveBase() = default;

  /** @brief Execute a request PDU and return the response PDU. */
  [[nodiscard]] std::vector<uint8_t> ExecutePdu(core::Span<const uint8_t> request) {
    std::vector<uint8_t> response(core::kMaxPduSize);
    response.resize(server_.ProcessPdu(bank_, request, response));
    return response;
  }

  uint8_t id_;
  RegisterBank bank_;
  core::Server server_;
};

}  // namespace supermb
