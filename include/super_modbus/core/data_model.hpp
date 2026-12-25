#pragma once

#include <stddef.h>
#include <stdint.h>
#include "../common/exception_code.hpp"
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
  /** @brief Any function code the library does not know. `request` and `out` exclude the function code itself. */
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
