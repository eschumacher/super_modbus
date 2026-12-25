#pragma once

// Helpers shared by the tests that run the same cases over RTU, ASCII and TCP.

#include <algorithm>
#include <cstdint>
#include <deque>
#include <limits>
#include <vector>
#include "super_modbus/ascii/ascii_master.hpp"
#include "super_modbus/ascii/ascii_slave.hpp"
#include "super_modbus/core/core.hpp"
#include "super_modbus/rtu/rtu_master.hpp"
#include "super_modbus/rtu/rtu_slave.hpp"
#include "super_modbus/tcp/tcp_master.hpp"
#include "super_modbus/tcp/tcp_slave.hpp"

namespace supermb::test {

using Bytes = std::vector<uint8_t>;

/**
 * @brief A transport that plays a script: the nth reply becomes readable when the nth request has been written.
 *
 * An empty reply stands for a request that is never answered.
 */
class ScriptedTransport : public PollingTransport {
 public:
  std::vector<Bytes> replies;
  std::vector<Bytes> written;
  bool fail_write{false};
  bool fail_flush{false};
  bool closed{false};                                // the other side has closed the connection
  size_t chunk{std::numeric_limits<size_t>::max()};  // most bytes one Read() returns

  /** @brief Make bytes readable right away, as if the other side had sent them unasked. */
  void Receive(const Bytes &bytes) { rx_.insert(rx_.end(), bytes.begin(), bytes.end()); }

  int ReadAvailable(core::ByteSpan buffer) override {
    const size_t count = std::min({buffer.size(), rx_.size(), chunk});
    std::copy_n(rx_.begin(), count, buffer.begin());
    rx_.erase(rx_.begin(), rx_.begin() + static_cast<std::ptrdiff_t>(count));
    return count == 0 && closed ? -1 : static_cast<int>(count);
  }
  bool HasData() const { return !rx_.empty(); }
  int Write(core::ByteView data) override {
    if (fail_write) {
      return 0;
    }
    written.emplace_back(data.begin(), data.end());
    if (written.size() <= replies.size()) {
      Receive(replies[written.size() - 1]);
    }
    return static_cast<int>(data.size());
  }
  bool Flush() override { return !fail_flush; }

 private:
  std::deque<uint8_t> rx_;
};

/** @brief What differs between the three protocols, as far as the tests are concerned. */
template <typename MasterT, typename SlaveT, typename FramingT>
struct ProtocolBase {
  using Master = MasterT;
  using Slave = SlaveT;
  using Framing = FramingT;
  /** @brief Serial lines have broadcasts; TCP has transaction ids instead. */
  static constexpr bool kSerial = !FramingT::kHasTransactionId;

  static Bytes Frame(uint8_t unit_id, uint16_t transaction_id, const Bytes &pdu) {
    Bytes frame(FramingT::kMaxAduSize);
    frame.resize(FramingT::Encode(core::Adu(unit_id, transaction_id, pdu), frame));
    return frame;
  }

  struct Message {
    bool valid{false};
    uint8_t unit_id{0};
    uint16_t transaction_id{0};
    Bytes pdu;
  };

  /** @brief Decode exactly one frame; anything else is not valid. */
  static Message Unframe(const Bytes &frame, core::Direction direction) {
    typename FramingT::Decoder decoder(direction);
    core::ByteView in(frame);
    Message message;
    if (decoder.Next(in) && in.empty()) {
      const core::Adu adu = decoder.Frame();
      message = {true, adu.unit_id, adu.transaction_id, {adu.pdu.begin(), adu.pdu.end()}};
    }
    return message;
  }
};

struct Rtu : ProtocolBase<RtuMaster, RtuSlave, core::RtuFraming> {
  /** @brief Run a request PDU through Slave::Process() and return the response PDU. */
  template <typename SlaveT>
  static Bytes Execute(SlaveT &slave, const Bytes &pdu, uint8_t unit_id = 1) {
    RtuRequest request({unit_id, static_cast<FunctionCode>(pdu[0])});
    request.SetRawData(supermb::core::Span<const uint8_t>(pdu).Skip(1));
    return slave.Process(request).ToPdu();
  }
};

struct Ascii : ProtocolBase<AsciiMaster, AsciiSlave, core::AsciiFraming> {
  static Bytes Execute(AsciiSlave &slave, const Bytes &pdu, uint8_t unit_id = 1) {
    return Rtu::Execute(slave, pdu, unit_id);
  }
};

struct Tcp : ProtocolBase<TcpMaster, TcpSlave, core::MbapFraming> {
  static Bytes Execute(TcpSlave &slave, const Bytes &pdu, uint8_t unit_id = 1) {
    TcpRequest request({1, unit_id, static_cast<FunctionCode>(pdu[0])});
    request.SetRawData(supermb::core::Span<const uint8_t>(pdu).Skip(1));
    return slave.Process(request).ToPdu();
  }
};

}  // namespace supermb::test
