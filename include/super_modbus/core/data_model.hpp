#pragma once

#include <stddef.h>
#include <stdint.h>
#include "exception_code.hpp"
#include "span.hpp"
#include "views.hpp"

namespace supermb {
namespace core {

/**
 * @brief What a server exposes. Implement it to connect Modbus to your application's data.
 *
 * Override only what you support; everything else answers "illegal function". Each handler gets a whole block, already
 * checked against the protocol limits and the 16-bit address space, so it can validate the range once and apply writes
 * atomically. Return ExceptionCode::kNone on success; any other value is sent to the client as an exception.
 */
class DataModel {
 public:
  virtual ExceptionCode ReadCoils(uint16_t /*address*/, MutableBitView /*out*/) { return Unsupported(); }
  virtual ExceptionCode ReadDiscreteInputs(uint16_t /*address*/, MutableBitView /*out*/) { return Unsupported(); }
  virtual ExceptionCode ReadHoldingRegisters(uint16_t /*address*/, MutableRegisterView /*out*/) {
    return Unsupported();
  }
  virtual ExceptionCode ReadInputRegisters(uint16_t /*address*/, MutableRegisterView /*out*/) { return Unsupported(); }

  /** @brief Function codes 5 and 15. */
  virtual ExceptionCode WriteCoils(uint16_t /*address*/, BitView /*values*/) { return Unsupported(); }
  /** @brief Function codes 6, 16, the write half of 23, and 22 (as a read followed by a write). */
  virtual ExceptionCode WriteHoldingRegisters(uint16_t /*address*/, RegisterView /*values*/) { return Unsupported(); }

  /**
   * @brief Whether the holding register at `address` is a wide one: 32 bits at one address, as in Enron (Daniel)
   *        Modbus, where 5001 to 5999 are integers and 7001 to 7999 floats.
   *
   * It is asked about the first address of every request to read or write registers. If you say true, the request goes
   * to the handlers below instead of those above, its quantity counts values of 32 bits, and four bytes are sent for
   * each. A request that starts at a wide register and runs on to addresses that are not is for you to refuse, with
   * kIllegalDataAddress, and so is the reverse. Function codes 22 and 23 know registers of 16 bits only.
   */
  virtual bool IsWideHoldingRegister(uint16_t /*address*/) { return false; }
  /** @brief The same for an input register (function code 4). */
  virtual bool IsWideInputRegister(uint16_t /*address*/) { return false; }
  virtual ExceptionCode ReadWideHoldingRegisters(uint16_t /*address*/, MutableWideRegisterView /*out*/) {
    return Unsupported();
  }
  virtual ExceptionCode ReadWideInputRegisters(uint16_t /*address*/, MutableWideRegisterView /*out*/) {
    return Unsupported();
  }
  /** @brief Function codes 6 and 16. */
  virtual ExceptionCode WriteWideHoldingRegisters(uint16_t /*address*/, WideRegisterView /*values*/) {
    return Unsupported();
  }

  /** @brief Fill `out` (31 registers, the protocol maximum) and set `count` to the number queued. */
  virtual ExceptionCode ReadFifo(uint16_t /*address*/, MutableRegisterView /*out*/, uint16_t & /*count*/) {
    return Unsupported();
  }
  virtual ExceptionCode ReadFileRecord(uint16_t /*file*/, uint16_t /*record*/, MutableRegisterView /*out*/) {
    return Unsupported();
  }
  virtual ExceptionCode WriteFileRecord(uint16_t /*file*/, uint16_t /*record*/, RegisterView /*values*/) {
    return Unsupported();
  }

  virtual ExceptionCode ReadExceptionStatus(uint8_t & /*status*/) { return Unsupported(); }
  /** @brief Write the server id, run indicator and any extra data to `out`; set `size` to the bytes written. */
  virtual ExceptionCode ReportServerId(ByteSpan /*out*/, size_t & /*size*/) { return Unsupported(); }
  /** @brief Diagnostics other than sub-function 0 (loopback), which the server answers itself. */
  virtual ExceptionCode Diagnostics(uint16_t /*sub_function*/, ByteView /*data*/, ByteSpan /*out*/, size_t & /*size*/) {
    return Unsupported();
  }
  /**
   * @brief One object of the device identification (function code 43, MEI type 14; see device_id.hpp).
   *
   * Point `value` at the object's bytes, normally text: `value = DeviceIdText("Acme")`. They are copied before the
   * server returns. Return kIllegalDataAddress for an object the device does not have; objects 0 (vendor name),
   * 1 (product code) and 2 (revision) are mandatory. The server does the rest: categories, responses that
   * continue in the next one, and requests for a single object.
   */
  virtual ExceptionCode ReadDeviceIdObject(uint8_t /*object_id*/, ByteView & /*value*/) { return Unsupported(); }
  /**
   * @brief Any function code the library does not know, and function code 43 with any MEI type but 14.
   *
   * `request` and `out` exclude the function code itself.
   */
  virtual ExceptionCode HandleCustom(uint8_t /*function_code*/, ByteView /*request*/, ByteSpan /*out*/,
                                     size_t & /*size*/) {
    return Unsupported();
  }

 protected:
  DataModel() = default;
  DataModel(const DataModel &) = default;
  DataModel &operator=(const DataModel &) = default;
  // Protected and non-virtual: the library never owns a model, and a virtual destructor would need operator delete
  ~DataModel() = default;

  static ExceptionCode Unsupported() { return ExceptionCode::kIllegalFunction; }
};

}  // namespace core
}  // namespace supermb
