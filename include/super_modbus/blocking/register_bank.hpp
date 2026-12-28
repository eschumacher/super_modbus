#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>
#include "../core/data_model.hpp"
#include "../core/device_id.hpp"
#include "address_map.hpp"
#include "address_span.hpp"
#include "wire_format_options.hpp"

namespace supermb {

/**
 * @brief Ready-made in-memory core::DataModel, used by RtuSlave, TcpSlave and AsciiSlave.
 *
 * Only addresses that have been added exist; anything else answers "illegal data address". Not synchronised, unless
 * you give it a mutex (SetMutex()) and hold that mutex whenever you touch it from a thread other than the one that
 * serves requests.
 */
class RegisterBank : public core::DataModel {
 public:
  explicit RegisterBank(uint8_t server_id, WordOrder word_order = WordOrder::HighWordFirst)
      : server_id_(server_id),
        word_order_(word_order) {}

  void SetServerId(uint8_t server_id) noexcept { server_id_ = server_id; }

  /**
   * @brief Have requests lock `mutex` while they read or write values here: anything with lock() and unlock(), such
   *        as std::mutex or an RTOS mutex in a wrapper. See SlaveBase::SetMutex().
   */
  template <typename Mutex>
  void SetMutex(Mutex &mutex) noexcept {
    mutex_ = &mutex;
    lock_ = [](void *held) { static_cast<Mutex *>(held)->lock(); };
    unlock_ = [](void *held) { static_cast<Mutex *>(held)->unlock(); };
  }

  AddressMap<uint16_t> &HoldingRegisters() { return holding_registers_; }
  AddressMap<uint16_t> &InputRegisters() { return input_registers_; }
  /** @brief Registers of 32 bits at each address (Enron Modbus). They go before a 16-bit register at the same one. */
  AddressMap<uint32_t> &WideHoldingRegisters() { return wide_holding_registers_; }
  AddressMap<uint32_t> &WideInputRegisters() { return wide_input_registers_; }
  AddressMap<bool> &Coils() { return coils_; }
  AddressMap<bool> &DiscreteInputs() { return discrete_inputs_; }

  void AddFloatRange(uint16_t start_register, uint16_t register_count);
  bool SetFloat(size_t float_index, float value);
  void SetFifo(uint16_t address, std::vector<uint16_t> values) { fifos_[address] = std::move(values); }
  /**
   * @brief Set an object of the device identification (function code 43/14).
   * @return false if the object number is reserved (7 to 0x7F) or the value is longer than fits in a response
   */
  bool SetDeviceIdObject(uint8_t object_id, std::string_view value);

  // core::DataModel
  ExceptionCode ReadCoils(uint16_t address, core::MutableBitView out) override;
  ExceptionCode ReadDiscreteInputs(uint16_t address, core::MutableBitView out) override;
  ExceptionCode ReadHoldingRegisters(uint16_t address, core::MutableRegisterView out) override;
  ExceptionCode ReadInputRegisters(uint16_t address, core::MutableRegisterView out) override;
  ExceptionCode WriteCoils(uint16_t address, core::BitView values) override;
  ExceptionCode WriteHoldingRegisters(uint16_t address, core::RegisterView values) override;
  bool IsWideHoldingRegister(uint16_t address) override { return wide_holding_registers_.Has(address); }
  bool IsWideInputRegister(uint16_t address) override { return wide_input_registers_.Has(address); }
  ExceptionCode ReadWideHoldingRegisters(uint16_t address, core::MutableWideRegisterView out) override;
  ExceptionCode ReadWideInputRegisters(uint16_t address, core::MutableWideRegisterView out) override;
  ExceptionCode WriteWideHoldingRegisters(uint16_t address, core::WideRegisterView values) override;
  ExceptionCode ReadFifo(uint16_t address, core::MutableRegisterView out, uint16_t &count) override;
  ExceptionCode ReadFileRecord(uint16_t file, uint16_t record, core::MutableRegisterView out) override;
  ExceptionCode WriteFileRecord(uint16_t file, uint16_t record, core::RegisterView values) override;
  ExceptionCode ReadExceptionStatus(uint8_t &status) override;
  ExceptionCode ReportServerId(core::ByteSpan out, size_t &size) override;
  ExceptionCode Diagnostics(uint16_t sub_function, core::ByteView data, core::ByteSpan out, size_t &size) override;
  ExceptionCode ReadDeviceIdObject(uint8_t object_id, core::ByteView &value) override;

 private:
  /** @brief Holds the mutex of SetMutex(), if there is one, for as long as a request touches the values. */
  class Guard {
   public:
    explicit Guard(const RegisterBank &bank) noexcept
        : bank_(bank) {
      if (bank_.lock_ != nullptr) {
        bank_.lock_(bank_.mutex_);
      }
    }
    ~Guard() {
      if (bank_.unlock_ != nullptr) {
        bank_.unlock_(bank_.mutex_);
      }
    }
    Guard(const Guard &) = delete;
    Guard &operator=(const Guard &) = delete;
    Guard(Guard &&) = delete;
    Guard &operator=(Guard &&) = delete;

   private:
    const RegisterBank &bank_;
  };

  uint8_t server_id_;
  WordOrder word_order_;
  void *mutex_{nullptr};
  void (*lock_)(void *){nullptr};
  void (*unlock_)(void *){nullptr};
  AddressMap<uint16_t> holding_registers_{};
  AddressMap<uint16_t> input_registers_{};
  AddressMap<uint32_t> wide_holding_registers_{};
  AddressMap<uint32_t> wide_input_registers_{};
  AddressMap<bool> coils_{};
  AddressMap<bool> discrete_inputs_{};
  std::unordered_map<uint16_t, std::vector<uint16_t>> fifos_{};
  std::unordered_map<uint32_t, std::vector<uint16_t>> file_records_{};  // key: file << 16 | record
  std::map<uint8_t, std::string> device_id_{};

  // Registers holding 32-bit floats, kept as register values so any alignment reads back correctly
  uint16_t float_start_{0};
  std::vector<uint16_t> float_registers_{};
};

}  // namespace supermb
