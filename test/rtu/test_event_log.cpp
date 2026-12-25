#include <gtest/gtest.h>
#include <vector>
#include "super_modbus/common/address_span.hpp"
#include "super_modbus/common/exception_code.hpp"
#include "super_modbus/common/function_code.hpp"
#include "super_modbus/rtu/rtu_request.hpp"
#include "super_modbus/rtu/rtu_response.hpp"
#include "super_modbus/rtu/rtu_slave.hpp"

using supermb::AddressSpan;
using supermb::ExceptionCode;
using supermb::FunctionCode;
using supermb::RtuRequest;
using supermb::RtuResponse;
using supermb::RtuSlave;

TEST(EventLog, EventLogPopulation) {
  static constexpr uint8_t kSlaveId{1};

  RtuSlave slave{kSlaveId};
  slave.AddHoldingRegisters({0, 10});

  // Generate multiple events
  RtuRequest req1{{kSlaveId, FunctionCode::kReadHR}};
  req1.SetAddressSpan({0, 5});
  slave.Process(req1);

  RtuRequest req2{{kSlaveId, FunctionCode::kWriteSingleReg}};
  req2.SetWriteSingleRegisterData(0, 0x1234);
  slave.Process(req2);

  RtuRequest req3{{kSlaveId, FunctionCode::kReadExceptionStatus}};
  slave.Process(req3);

  // Get event log
  RtuRequest log_req{{kSlaveId, FunctionCode::kGetComEventLog}};
  RtuResponse log_resp = slave.Process(log_req);

  EXPECT_EQ(log_resp.GetExceptionCode(), ExceptionCode::kAcknowledge);
  auto data = log_resp.GetData();
  ASSERT_GE(data.size(), 7);
  EXPECT_EQ(data[0], data.size() - 1);  // Byte count

  // Verify structure (standard Modbus big-endian: high byte first)
  EXPECT_EQ(data[1], 0x00);  // Status
  EXPECT_EQ(data[2], 0x00);
  uint16_t event_count = (static_cast<uint16_t>(data[3]) << 8) | data[4];
  uint16_t message_count = (static_cast<uint16_t>(data[5]) << 8) | data[6];

  EXPECT_GE(event_count, 3);
  EXPECT_GE(message_count, 3);

  // Newest first: the log request arrived, then the response and arrival of each of the three requests
  EXPECT_EQ(std::vector<uint8_t>(data.begin() + 7, data.end()),
            (std::vector<uint8_t>{0x80, 0x40, 0x80, 0x40, 0x80, 0x40, 0x80}));
}

TEST(EventLog, EventLogOverflow) {
  static constexpr uint8_t kSlaveId{2};

  RtuSlave slave{kSlaveId};
  slave.AddHoldingRegisters({0, 10});

  // Generate more than 64 events to test overflow
  for (int i = 0; i < 70; ++i) {
    RtuRequest req{{kSlaveId, FunctionCode::kReadHR}};
    req.SetAddressSpan({0, 1});
    slave.Process(req);
  }

  // Get event log
  RtuRequest log_req{{kSlaveId, FunctionCode::kGetComEventLog}};
  RtuResponse log_resp = slave.Process(log_req);

  EXPECT_EQ(log_resp.GetExceptionCode(), ExceptionCode::kAcknowledge);
  auto data = log_resp.GetData();
  ASSERT_GE(data.size(), 7);
  EXPECT_EQ(data[0], data.size() - 1);  // Byte count

  uint16_t event_count = (static_cast<uint16_t>(data[3]) << 8) | data[4];
  uint16_t message_count = (static_cast<uint16_t>(data[5]) << 8) | data[6];

  // Event count should continue incrementing
  EXPECT_GE(event_count, 70);
  EXPECT_GE(message_count, 70);

  // But log entries should be capped at 64
  EXPECT_EQ(data.size(), 7 + 64);
}

TEST(EventLog, EventLogContent) {
  static constexpr uint8_t kSlaveId{3};

  RtuSlave slave{kSlaveId};
  slave.AddHoldingRegisters({0, 10});

  // Generate specific events
  RtuRequest req1{{kSlaveId, FunctionCode::kReadHR}};
  req1.SetAddressSpan({0, 1});
  slave.Process(req1);

  RtuRequest req2{{kSlaveId, FunctionCode::kWriteSingleReg}};
  req2.SetWriteSingleRegisterData(0, 0x5678);
  slave.Process(req2);

  // Get event log
  RtuRequest log_req{{kSlaveId, FunctionCode::kGetComEventLog}};
  RtuResponse log_resp = slave.Process(log_req);

  EXPECT_EQ(log_resp.GetExceptionCode(), ExceptionCode::kAcknowledge);
  auto data = log_resp.GetData();
  ASSERT_GE(data.size(), 7);
  EXPECT_EQ(data[0], data.size() - 1);  // Byte count

  // One byte per event: 0x80 = message received, 0x40 = normal response sent
  EXPECT_EQ(std::vector<uint8_t>(data.begin() + 7, data.end()), (std::vector<uint8_t>{0x80, 0x40, 0x80, 0x40, 0x80}));
}

TEST(EventLog, MessageCountTracking) {
  static constexpr uint8_t kSlaveId{4};

  RtuSlave slave{kSlaveId};
  slave.AddHoldingRegisters({0, 10});

  // Process multiple requests
  for (int i = 0; i < 10; ++i) {
    RtuRequest req{{kSlaveId, FunctionCode::kReadHR}};
    req.SetAddressSpan({0, 1});
    slave.Process(req);
  }

  // Get event log
  RtuRequest log_req{{kSlaveId, FunctionCode::kGetComEventLog}};
  RtuResponse log_resp = slave.Process(log_req);

  EXPECT_EQ(log_resp.GetExceptionCode(), ExceptionCode::kAcknowledge);
  auto data = log_resp.GetData();
  ASSERT_GE(data.size(), 7);
  EXPECT_EQ(data[0], data.size() - 1);  // Byte count

  uint16_t message_count = (static_cast<uint16_t>(data[5]) << 8) | data[6];
  EXPECT_GE(message_count, 11);  // 10 read requests + 1 event log request
}

TEST(EventLog, EventLogAfterException) {
  static constexpr uint8_t kSlaveId{5};

  RtuSlave slave{kSlaveId};
  slave.AddHoldingRegisters({0, 10});

  // Generate a request that causes exception
  RtuRequest bad_req{{kSlaveId, FunctionCode::kReadHR}};
  bad_req.SetAddressSpan({100, 5});  // Invalid address
  slave.Process(bad_req);

  // Get event log - should still track the event
  RtuRequest log_req{{kSlaveId, FunctionCode::kGetComEventLog}};
  RtuResponse log_resp = slave.Process(log_req);

  EXPECT_EQ(log_resp.GetExceptionCode(), ExceptionCode::kAcknowledge);
  auto data = log_resp.GetData();
  ASSERT_GE(data.size(), 7);
  EXPECT_EQ(data[0], data.size() - 1);  // Byte count

  uint16_t event_count = (static_cast<uint16_t>(data[3]) << 8) | data[4];
  uint16_t message_count = (static_cast<uint16_t>(data[5]) << 8) | data[6];

  EXPECT_EQ(event_count, 0);    // Only successful requests are counted
  EXPECT_EQ(message_count, 2);  // Bad request + event log request
  EXPECT_EQ(data[7], 0x80);     // Event log request received
  EXPECT_EQ(data[8], 0x41);     // Exception response sent
}
