#pragma once

#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>
#include "../core/framing.hpp"
#include "../core/server.hpp"
#include "byte_transport.hpp"
#include "address_span.hpp"
#include "register_bank.hpp"
#include "wire_format_options.hpp"
#include "../core/span.hpp"

namespace supermb {

/**
 * @brief What RtuSlave, AsciiSlave and TcpSlave have in common: a unit id and the registers and coils it serves.
 *
 * To serve your application's own data instead, implement core::DataModel and use core::ServerSession.
 *
 * **Threads.** A slave is not synchronized by itself. Serving a request reads and writes the same values as the
 * setters and getters here, so if one thread serves requests while others update values, give the slave a mutex with
 * SetMutex() and hold that mutex around your own access. The slave then locks it only while it executes a request,
 * never while it waits for one, so nobody is kept waiting. (Do not lock a mutex around Poll() instead: the thread in
 * Poll() would hold it nearly all the time.) Everything else about a slave belongs to the thread that serves it:
 * what it serves (AddHoldingRegisters() and the like), its settings, counters and trace.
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

  /**
   * @brief Add wide holding registers: 32 bits at each address, as in Enron (Daniel) Modbus, where 5001 to 5999 are
   *        integers and 7001 to 7999 floats.
   *
   * A client asks for them by the number of values and gets four bytes for each. An address that is added both ways is
   * a wide one. The word order is that of the options.
   */
  void AddWideHoldingRegisters(AddressSpan span) { bank_.WideHoldingRegisters().AddAddressSpan(span); }
  /** @brief The same for input registers (function code 4). */
  void AddWideInputRegisters(AddressSpan span) { bank_.WideInputRegisters().AddAddressSpan(span); }

  // Application access to the values. Setters return false, and getters nothing, for addresses that were not added.
  bool SetHoldingRegister(uint16_t address, uint16_t value) { return bank_.HoldingRegisters().Set(address, value); }
  bool SetInputRegister(uint16_t address, uint16_t value) { return bank_.InputRegisters().Set(address, value); }
  bool SetCoil(uint16_t address, bool value) { return bank_.Coils().Set(address, value); }
  bool SetDiscreteInput(uint16_t address, bool value) { return bank_.DiscreteInputs().Set(address, value); }
  [[nodiscard]] std::optional<uint16_t> GetHoldingRegister(uint16_t address) {
    return bank_.HoldingRegisters()[address];
  }
  [[nodiscard]] std::optional<bool> GetCoil(uint16_t address) { return bank_.Coils()[address]; }

  bool SetWideHoldingRegister(uint16_t address, uint32_t value) {
    return bank_.WideHoldingRegisters().Set(address, value);
  }
  bool SetWideInputRegister(uint16_t address, uint32_t value) { return bank_.WideInputRegisters().Set(address, value); }
  bool SetWideHoldingFloat(uint16_t address, float value) {
    return SetWideHoldingRegister(address, core::FloatToBits(value));
  }
  bool SetWideInputFloat(uint16_t address, float value) {
    return SetWideInputRegister(address, core::FloatToBits(value));
  }
  [[nodiscard]] std::optional<uint32_t> GetWideHoldingRegister(uint16_t address) {
    return bank_.WideHoldingRegisters()[address];
  }
  [[nodiscard]] std::optional<float> GetWideHoldingFloat(uint16_t address) {
    const auto bits = GetWideHoldingRegister(address);
    return bits.has_value() ? std::optional<float>(core::BitsToFloat(*bits)) : std::nullopt;
  }

  /**
   * @brief Add a float range: holding registers [start_register, start_register + register_count) store 32-bit floats.
   * Each float uses two registers. register_count must be even. For a whole float at each address, as in Enron
   * Modbus, use AddWideHoldingRegisters().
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

  /**
   * @brief Say what the device is, for clients that ask with Read Device Identification (function code 43/14).
   *
   * `slave.SetDeviceIdentification(core::device_id::kVendorName, "Acme")`. Objects 0 (vendor name), 1 (product
   * code) and 2 (revision) are mandatory once any is set; 3 to 6 are optional; 0x80 to 0xFF are your own. Until the
   * first object is set, the slave answers such requests with "illegal function".
   *
   * @return false if the object number is reserved (7 to 0x7F) or the value is longer than 244 bytes
   */
  bool SetDeviceIdentification(uint8_t object_id, std::string_view value) {
    return bank_.SetDeviceIdObject(object_id, value);
  }

  /**
   * @brief Answer requests addressed to any unit id, not only this slave's own.
   *
   * A TCP slave answers its own unit id and 0 and 255, which TCP clients use for "the device at this address".
   * Broadcasts on serial lines (unit 0) are executed and not answered either way.
   */
  void SetAcceptAnyUnitId(bool accept) noexcept { accept_any_unit_id_ = accept; }
  [[nodiscard]] bool GetAcceptAnyUnitId() const noexcept { return accept_any_unit_id_; }

  /**
   * @brief Execute a request PDU (function code, then data) and return the response PDU.
   *
   * For requests that reach you some other way than through a ByteTransport. A request the slave refuses gives an
   * exception response (function code + 0x80, exception code); whether to send a response at all (not to a
   * broadcast) is up to the caller.
   */
  [[nodiscard]] std::vector<uint8_t> ProcessPdu(core::ByteView request) {
    std::vector<uint8_t> response(core::kMaxPduSize);
    response.resize(server_.ProcessPdu(bank_, request, response));
    return response;
  }

  /**
   * @brief The registers, coils and other data of this slave as the core sees them: for a core::ServerSession or a
   *        TcpServer that serves them to many clients.
   */
  [[nodiscard]] core::DataModel &Model() noexcept { return bank_; }

  /**
   * @brief Let other threads read and update this slave's values while one thread serves it.
   *
   * The slave locks `mutex` while it executes a request, and at no other time. Lock the same mutex around your own
   * calls of the setters and getters from other threads; holding it over several of them makes them one change, as
   * far as clients can see. `mutex` is anything with lock() and unlock(), and has to outlive the slave's serving.
   *
   *     std::mutex mutex;
   *     slave.SetMutex(mutex);
   *     // the serving thread:  while (running) slave.Poll(transport, 100);     or a TcpServer's Poll()
   *     // any other thread:    { std::lock_guard<std::mutex> lock(mutex); slave.SetInputRegister(0, value); }
   *
   * Call it before serving starts. A request that reads and writes (function code 23) locks twice, and the device
   * identification is not to be changed while requests are served.
   */
  template <typename Mutex>
  void SetMutex(Mutex &mutex) noexcept {
    bank_.SetMutex(mutex);
  }

  /**
   * @brief Have `function` told all bytes that Poll() and ProcessIncomingFrame() receive and every reply they send:
   *        `slave.SetTrace(&TracePrinter::Trace, &printer)` prints them. A null function turns tracing off.
   */
  void SetTrace(core::TraceFunction function, void *context = nullptr) { tracer_.Set(function, context); }

  /** @brief What Poll() and ProcessIncomingFrame() have received so far, and what became of it. */
  [[nodiscard]] const core::ServerCounters &Counters() const noexcept { return counters_; }
  void ResetCounters() noexcept { counters_ = core::ServerCounters(); }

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

  uint8_t id_;
  RegisterBank bank_;
  core::Server server_;
  core::ServerCounters counters_{};
  core::Tracer tracer_;
  bool accept_any_unit_id_{false};
};

/**
 * @brief A Modbus slave (server) for one way of framing: see RtuSlave, AsciiSlave and TcpSlave.
 *
 * It waits for requests inside the transport and has no sleep or polling loop of its own. RtuSlave over a TCP
 * transport is RTU over TCP.
 */
template <typename Framing>
class BasicSlave final : public SlaveBase {
 public:
  explicit BasicSlave(uint8_t unit_id, WireFormatOptions options = {})
      : SlaveBase(unit_id, options) {}

  /**
   * @brief Serve one request, if one arrives within `wait_ms`.
   *
   * With `wait_ms` 0 this returns at once when no request is waiting, so it can be called from a loop that has other
   * work to do. A thread that only serves requests passes a longer wait (or kWaitForever) and needs no sleep of its
   * own: it is woken by the transport the moment a request arrives.
   *
   * Once the first bytes of a request are there, the rest of it has 100 ms to arrive.
   *
   * @param transport Where requests come from and replies go to
   * @param wait_ms How long to wait for a request to start: 0 does not wait, kWaitForever has no limit
   * @return true if a request was executed (a broadcast is executed without a reply); false if none arrived, it was
   *         invalid or meant for another unit, or the reply could not be written
   */
  bool Poll(ByteTransport &transport, uint32_t wait_ms = 0);

  /**
   * @brief Serve one request that arrives completely within `timeout_ms`.
   * @param timeout_ms For the whole request frame; 0 = no limit
   * @return As Poll()
   */
  bool ProcessIncomingFrame(ByteTransport &transport, uint32_t timeout_ms = 1000);
};

extern template class BasicSlave<core::RtuFraming>;
extern template class BasicSlave<core::AsciiFraming>;
extern template class BasicSlave<core::MbapFraming>;

/**
 * @brief Modbus RTU slave (server): binary frames with a CRC, for serial lines.
 *
 * Add the registers and coils it serves (SlaveBase), then call Poll() or ProcessIncomingFrame() with your transport.
 */
using RtuSlave = BasicSlave<core::RtuFraming>;

/** @brief Modbus ASCII slave (server): frames of hexadecimal text with an LRC, for serial lines. */
using AsciiSlave = BasicSlave<core::AsciiFraming>;

/**
 * @brief Modbus TCP slave (server), for one connection; over a datagram transport, Modbus UDP. For many TCP clients
 *        at once, hand it to a TcpServer.
 */
using TcpSlave = BasicSlave<core::MbapFraming>;

}  // namespace supermb
