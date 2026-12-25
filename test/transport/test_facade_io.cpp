// How the blocking classes behave on transports that split, join, delay or drop bytes
#include <algorithm>
#include <array>
#include <cstdint>
#include <deque>
#include <functional>
#include <gtest/gtest.h>
#include <span>
#include <thread>
#include <vector>
#include "super_modbus/ascii/ascii_master.hpp"
#include "super_modbus/ascii/ascii_slave.hpp"
#include "super_modbus/rtu/rtu_master.hpp"
#include "super_modbus/rtu/rtu_slave.hpp"
#include "super_modbus/tcp/tcp_master.hpp"
#include "super_modbus/tcp/tcp_slave.hpp"
#include "udp_transport.hpp"

using namespace supermb;  // NOLINT(google-build-using-namespace)

namespace {

using Queue = std::deque<uint8_t>;

/** @brief One end of an in-memory cable that delivers at most `chunk` bytes per read. */
class Cable : public ByteTransport {
 public:
  Cable(Queue &rx, Queue &tx, size_t chunk)
      : rx_(rx),
        tx_(tx),
        chunk_(chunk) {}

  int Read(std::span<uint8_t> buffer) override {
    if (rx_.empty() && on_starved) {
      on_starved();
    }
    const size_t count = std::min({buffer.size(), rx_.size(), chunk_});
    std::copy_n(rx_.begin(), count, buffer.begin());
    rx_.erase(rx_.begin(), rx_.begin() + static_cast<std::ptrdiff_t>(count));
    return static_cast<int>(count);
  }
  bool HasData() const override {
    if (rx_.empty() && on_starved) {
      on_starved();
    }
    return !rx_.empty();
  }
  size_t AvailableBytes() const override { return rx_.size(); }
  int Write(std::span<const uint8_t> data) override {
    tx_.insert(tx_.end(), data.begin(), data.end());
    return static_cast<int>(data.size());
  }
  bool Flush() override { return true; }

  std::function<void()> on_starved;  // lets the other end run

 private:
  Queue &rx_;
  Queue &tx_;
  size_t chunk_;
};

template <typename MasterT, typename SlaveT>
struct Protocol {
  using Master = MasterT;
  using Slave = SlaveT;
};

template <typename P>
class FacadeIo : public ::testing::Test {
 protected:
  struct Link {
    explicit Link(size_t chunk)
        : slave_port(to_slave, to_master, chunk),
          master_port(to_master, to_slave, chunk) {
      slave.AddHoldingRegisters({0, 200});
      slave.AddCoils({0, 200});
      master_port.on_starved = [this] {
        while (!to_slave.empty() && slave.Poll(slave_port)) {
        }
      };
    }
    Queue to_slave;
    Queue to_master;
    Cable slave_port;
    Cable master_port;
    typename P::Slave slave{1};
    typename P::Master master{master_port};
  };
};

using Protocols =
    ::testing::Types<Protocol<RtuMaster, RtuSlave>, Protocol<AsciiMaster, AsciiSlave>, Protocol<TcpMaster, TcpSlave>>;
TYPED_TEST_SUITE(FacadeIo, Protocols);

}  // namespace

TYPED_TEST(FacadeIo, EveryOperationWorksWithAnyChunkSize) {
  for (size_t chunk : {1, 3, 8, 1000}) {
    SCOPED_TRACE(chunk);
    typename TestFixture::Link link(chunk);
    auto &master = link.master;
    std::vector<uint16_t> values(100);
    for (size_t i = 0; i < values.size(); ++i) {
      values[i] = static_cast<uint16_t>(i * 331);
    }
    const std::array<bool, 11> coils{true, false, true, true, false, false, false, true, true, false, true};

    EXPECT_TRUE(master.WriteMultipleRegisters(1, 5, values));
    EXPECT_EQ(master.ReadHoldingRegisters(1, 5, 100), values);
    EXPECT_TRUE(master.WriteMultipleCoils(1, 3, coils));
    EXPECT_EQ(master.ReadCoils(1, 3, 11), std::vector<bool>(coils.begin(), coils.end()));
    EXPECT_TRUE(master.WriteSingleRegister(1, 0, 0xFFFE));
    EXPECT_TRUE(master.MaskWriteRegister(1, 0, 0x00FF, 0x1200));
    EXPECT_EQ(master.ReadHoldingRegisters(1, 0, 1), (std::vector<uint16_t>{0x12FE}));
    EXPECT_EQ(master.ReadWriteMultipleRegisters(1, 0, 2, 1, std::array<uint16_t, 1>{77}),
              (std::vector<uint16_t>{0x12FE, 77}));
    EXPECT_EQ(master.ReadExceptionStatus(1), 0);
    EXPECT_EQ(master.Diagnostics(1, 0, std::array<uint8_t, 2>{0xA5, 0x37}), (std::vector<uint8_t>{0, 0, 0xA5, 0x37}));
    EXPECT_EQ(master.GetComEventCounter(1), std::make_pair(uint8_t{0}, uint16_t{10}));
    EXPECT_EQ(master.ReportSlaveID(1), (std::vector<uint8_t>{1, 0xFF}));
    EXPECT_TRUE(master.GetComEventLog(1).has_value());

    link.slave.SetFIFOQueue(4, {10, 20, 30});
    EXPECT_EQ(master.ReadFIFOQueue(1, 4), (std::vector<uint16_t>{10, 20, 30}));
    const std::vector<std::tuple<uint16_t, uint16_t, std::vector<uint16_t>>> files{{4, 1, {1, 2}}, {3, 9, {3}}};
    EXPECT_TRUE(master.WriteFileRecord(1, files));
    const std::vector<std::tuple<uint16_t, uint16_t, uint16_t>> wanted{{4, 1, 2}, {3, 9, 1}};
    EXPECT_EQ(master.ReadFileRecord(1, wanted), (FileRecordMap{{{4, 1}, {1, 2}}, {{3, 9}, {3}}}));
    EXPECT_EQ(master.GetLastStatus(), core::Status::kOk);
  }
}

TYPED_TEST(FacadeIo, PipelinedRequestsAreAllAnswered) {
  typename TestFixture::Link source(1000);
  source.master_port.on_starved = nullptr;
  Queue requests;
  for (uint16_t i = 0; i < 3; ++i) {
    // Capture each request by letting it time out unanswered
    if constexpr (std::is_same_v<typename TypeParam::Master, TcpMaster>) {
      TcpRequest request{{static_cast<uint16_t>(i), 1, FunctionCode::kWriteSingleReg}};
      request.SetWriteSingleRegisterData(static_cast<uint16_t>(i), static_cast<uint16_t>(i + 100));
      (void)source.master.SendRequest(request, 1);
    } else {
      RtuRequest request{{1, FunctionCode::kWriteSingleReg}};
      request.SetWriteSingleRegisterData(static_cast<uint16_t>(i), static_cast<uint16_t>(i + 100));
      (void)source.master.SendRequest(request, 1);
    }
    EXPECT_EQ(source.master.GetLastStatus(), core::Status::kTimeout);
  }
  // All three arrived in one burst
  EXPECT_TRUE(source.slave.Poll(source.slave_port));
  EXPECT_TRUE(source.slave.Poll(source.slave_port));
  EXPECT_TRUE(source.slave.Poll(source.slave_port));
  EXPECT_FALSE(source.slave.Poll(source.slave_port));
  for (uint16_t i = 0; i < 3; ++i) {
    EXPECT_EQ(source.slave.GetHoldingRegister(static_cast<uint16_t>(i)), i + 100);
  }
}

TYPED_TEST(FacadeIo, FailuresAreExplained) {
  typename TestFixture::Link link(1000);
  EXPECT_FALSE(link.master.ReadHoldingRegisters(1, 500, 1).has_value());
  EXPECT_EQ(link.master.GetLastStatus(), core::Status::kException);
  EXPECT_EQ(link.master.GetLastException(), ExceptionCode::kIllegalDataAddress);

  EXPECT_FALSE(link.master.ReadHoldingRegisters(1, 0, 126).has_value());
  EXPECT_EQ(link.master.GetLastStatus(), core::Status::kInvalidArgument);
  EXPECT_EQ(link.master.GetLastException(), ExceptionCode::kNone);

  link.master.SetTimeout(20);
  EXPECT_FALSE(link.master.ReadHoldingRegisters(9, 0, 1).has_value());  // nobody there
  EXPECT_EQ(link.master.GetLastStatus(), core::Status::kTimeout);
}

TYPED_TEST(FacadeIo, UnitZero) {
  typename TestFixture::Link link(1000);
  link.master.SetTimeout(20);
  if constexpr (std::is_same_v<typename TypeParam::Master, TcpMaster>) {
    // The device at the other end of the connection: answered like any other request
    EXPECT_TRUE(link.master.WriteSingleRegister(0, 3, 0x1234));
    EXPECT_EQ(link.master.ReadHoldingRegisters(0, 3, 1), std::vector<uint16_t>{0x1234});
    EXPECT_EQ(link.master.ReadHoldingRegisters(255, 3, 1), std::vector<uint16_t>{0x1234});
    EXPECT_FALSE(link.master.ReadHoldingRegisters(2, 3, 1).has_value());
    link.slave.SetAcceptAnyUnitId(true);
    EXPECT_EQ(link.master.ReadHoldingRegisters(2, 3, 1), std::vector<uint16_t>{0x1234});
  } else {
    // A broadcast: carried out by the slave, answered by nobody
    EXPECT_TRUE(link.master.WriteSingleRegister(0, 3, 0x1234));
    EXPECT_TRUE(link.slave.Poll(link.slave_port));
    EXPECT_TRUE(link.to_master.empty());
    EXPECT_EQ(link.slave.GetHoldingRegister(3), 0x1234);
  }
}

TEST(FacadeIoRtu, AcknowledgeExceptionIsNotSuccess) {
  Queue to_slave;
  Queue to_master;
  Cable port(to_master, to_slave, 1000);
  RtuMaster master(port);
  uint8_t frame[8];
  const uint8_t pdu[]{0x86, 0x05};
  const size_t size = core::RtuFraming::Encode(core::Adu(1, 0, pdu), frame);
  to_master.assign(frame, frame + size);
  EXPECT_FALSE(master.WriteSingleRegister(1, 0, 1));
  EXPECT_EQ(master.GetLastException(), ExceptionCode::kAcknowledge);
}

TEST(FacadeIoRtu, RecoversFromNoiseBeforeARequest) {
  Queue to_slave{0x01, 0x10, 0x00, 0x00, 0x00, 0x7B, 0xF6};  // the start of a long write that never finishes
  Queue to_master;
  Cable port(to_slave, to_master, 1000);
  RtuSlave slave(1);
  slave.AddHoldingRegisters({0, 10});
  const uint8_t pdu[]{0x03, 0x00, 0x00, 0x00, 0x01};
  uint8_t frame[8];
  const size_t size = core::RtuFraming::Encode(core::Adu(1, 0, pdu), frame);
  to_slave.insert(to_slave.end(), frame, frame + size);
  EXPECT_TRUE(slave.ProcessIncomingFrame(port, 20));
  EXPECT_EQ(to_master.size(), 7U);
}

TEST(FacadeSlave, WholeAddressSpace) {
  RtuSlave slave(1);
  slave.AddHoldingRegisters({65535, 1});  // must terminate
  EXPECT_TRUE(slave.SetHoldingRegister(65535, 5));
  EXPECT_FALSE(slave.SetHoldingRegister(65534, 5));
}

#ifdef __linux__
TEST(FacadeIoUdp, TcpMasterWorksOverDatagrams) {
  const int server = ::socket(AF_INET, SOCK_DGRAM, 0);
  ASSERT_GE(server, 0);
  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  socklen_t length = sizeof(address);
  ASSERT_EQ(::bind(server, reinterpret_cast<struct sockaddr *>(&address), sizeof(address)), 0);
  ASSERT_EQ(::getsockname(server, reinterpret_cast<struct sockaddr *>(&address), &length), 0);

  std::thread device([server] {
    RegisterBank bank(1);
    bank.HoldingRegisters().AddAddressSpan({0, 100});
    core::ServerSession<core::MbapFraming> session(bank, 1);
    for (int i = 0; i < 2; ++i) {
      uint8_t request[512];
      uint8_t reply[core::MbapFraming::kMaxAduSize];
      sockaddr_in client{};
      socklen_t client_length = sizeof(client);
      const ssize_t n =
          ::recvfrom(server, request, sizeof(request), 0, reinterpret_cast<struct sockaddr *>(&client), &client_length);
      core::ByteView in(request, n > 0 ? static_cast<size_t>(n) : 0);
      const size_t size = session.Process(in, reply);
      (void)::sendto(server, reply, size, 0, reinterpret_cast<struct sockaddr *>(&client), client_length);
    }
  });

  UdpClientTransport transport("127.0.0.1", ntohs(address.sin_port));
  TcpMaster master(transport);
  const std::vector<uint16_t> values(100, 321);
  EXPECT_TRUE(master.WriteMultipleRegisters(1, 0, values));
  EXPECT_EQ(master.ReadHoldingRegisters(1, 0, 100), values);
  device.join();
  ::close(server);
}
#endif
