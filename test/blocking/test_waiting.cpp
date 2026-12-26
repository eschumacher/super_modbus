// How the blocking classes wait: inside the transport, and for no longer than they have to
#include <chrono>
#include <cstdint>
#include <deque>
#include <functional>
#include <gtest/gtest.h>
#include <limits>
#include <thread>
#include <vector>
#include "../support/test_support.hpp"

using namespace supermb;        // NOLINT(google-build-using-namespace)
using namespace supermb::test;  // NOLINT(google-build-using-namespace)
using core::Status;

namespace {

using Clock = std::chrono::steady_clock;

int64_t MsSince(Clock::time_point start) {
  return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count();
}

/** @brief Records how long each Read() was told to wait, and waits that long when it has nothing. */
class WaitingTransport : public ByteTransport {
 public:
  std::vector<uint32_t> waits;
  std::vector<Bytes> written;
  std::function<void(const Bytes &)> on_write;
  bool closed{false};
  size_t chunk{std::numeric_limits<size_t>::max()};  // most bytes one Read() returns
  uint32_t slow_ms{0};  // how long the next Read() that has bytes takes to hand them over, as on a busy machine

  void Receive(const Bytes &bytes) { rx_.insert(rx_.end(), bytes.begin(), bytes.end()); }

  int Read(core::ByteSpan buffer, uint32_t timeout_ms) override {
    waits.push_back(timeout_ms);
    if (rx_.empty()) {
      if (closed || timeout_ms == kWaitForever) {
        return -1;  // nothing will ever arrive
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(timeout_ms));
      return 0;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(slow_ms));
    slow_ms = 0;
    const size_t count = std::min({buffer.size(), rx_.size(), chunk});
    std::copy_n(rx_.begin(), count, buffer.begin());
    rx_.erase(rx_.begin(), rx_.begin() + static_cast<std::ptrdiff_t>(count));
    return static_cast<int>(count);
  }
  int Write(core::ByteView data) override {
    written.emplace_back(data.begin(), data.end());
    if (on_write) {
      on_write(written.back());
    }
    return static_cast<int>(data.size());
  }

 private:
  std::deque<uint8_t> rx_;
};

/** @brief Counts how often it is asked, and has bytes from the nth time on. */
class CountingTransport : public PollingTransport {
 public:
  int asked{0};
  int ready_at{1};
  int result{3};

  int ReadAvailable(core::ByteSpan buffer) override {
    ++asked;
    if (asked < ready_at) {
      return 0;
    }
    for (int i = 0; i < result; ++i) {
      buffer[static_cast<size_t>(i)] = static_cast<uint8_t>(i + 1);
    }
    return result;
  }
  int Write(core::ByteView data) override { return static_cast<int>(data.size()); }
};

template <typename P>
class Waiting : public ::testing::Test {
 public:
  const Bytes read_request{0x03, 0x00, 0x00, 0x00, 0x01};

  Waiting() { slave.AddHoldingRegisters({0, 10}); }

  /** @brief Answer every request with this PDU. */
  void AnswerWith(const Bytes &pdu) {
    transport.on_write = [this, pdu](const Bytes &request) {
      const auto message = P::Unframe(request, core::Direction::kRequest);
      transport.Receive(P::Frame(message.unit_id, message.transaction_id, pdu));
    };
  }

  WaitingTransport transport;
  typename P::Master master{transport};
  typename P::Slave slave{1};
};

using Protocols = ::testing::Types<Rtu, Ascii, Tcp>;
TYPED_TEST_SUITE(Waiting, Protocols);

}  // namespace

TYPED_TEST(Waiting, MasterWaitsInTheTransportUntilItsTimeout) {
  this->master.SetTimeout(30);
  const auto start = Clock::now();
  EXPECT_EQ(this->master.ReadHoldingRegisters(1, 0, 1).status(), Status::kTimeout);
  EXPECT_GE(MsSince(start), 29);  // the library counts whole milliseconds, so a wait can end up to one early

  // One wait for the whole timeout, not a series of short ones
  ASSERT_FALSE(this->transport.waits.empty());
  EXPECT_LE(this->transport.waits.size(), 2U);
  EXPECT_GE(this->transport.waits[0], 29U);
  for (const uint32_t wait : this->transport.waits) {
    EXPECT_GT(wait, 0U);
    EXPECT_LE(wait, 30U);
  }
}

TYPED_TEST(Waiting, AResponseThatIsAlreadyThereCountsWhenTheTimeIsUp) {
  // The time runs out while the request is being written: on a loaded machine, or on a slow serial line whose
  // Flush() waits until the last bit is out. What has arrived by then is still the answer.
  const Bytes response{0x03, 0x04, 0x12, 0x34, 0x56, 0x78};
  size_t cut = 1;  // the transport delivers the first 1/cut of the response
  this->master.SetTimeout(5);
  this->transport.on_write = [&](const Bytes &request) {
    const auto message = TypeParam::Unframe(request, core::Direction::kRequest);
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    Bytes frame = TypeParam::Frame(message.unit_id, message.transaction_id, response);
    frame.resize(frame.size() / cut);
    this->transport.Receive(frame);
  };
  EXPECT_EQ(this->master.ReadHoldingRegisters(1, 0, 2), (std::vector<uint16_t>{0x1234, 0x5678}));
  // There was no time left to wait with: the response was taken as it lay there
  ASSERT_FALSE(this->transport.waits.empty());
  for (const uint32_t wait : this->transport.waits) {
    EXPECT_EQ(wait, 0U);
  }

  // Half a response is not one, and the rest is not waited for either
  cut = 2;
  this->transport.waits.clear();
  EXPECT_EQ(this->master.ReadHoldingRegisters(1, 0, 2).status(), Status::kTimeout);
  ASSERT_FALSE(this->transport.waits.empty());
  for (const uint32_t wait : this->transport.waits) {
    EXPECT_EQ(wait, 0U);
  }
}

TYPED_TEST(Waiting, MasterWithoutATimeoutWaitsForAsLongAsItTakes) {
  this->master.SetTimeout(0);
  EXPECT_EQ(this->master.ReadHoldingRegisters(1, 0, 1).status(),
            Status::kTransportError);  // the test transport gives up, the master did not
  EXPECT_EQ(this->transport.waits, std::vector<uint32_t>{kWaitForever});
}

TYPED_TEST(Waiting, MasterReturnsAsSoonAsTheReplyIsThere) {
  this->master.SetTimeout(10000);
  this->AnswerWith({0x03, 0x02, 0x12, 0x34});
  const auto start = Clock::now();
  EXPECT_EQ(this->master.ReadHoldingRegisters(1, 0, 1), std::vector<uint16_t>{0x1234});
  EXPECT_LT(MsSince(start), 2000);
  for (const uint32_t wait : this->transport.waits) {
    EXPECT_GT(wait, 9000U);  // every read may wait for what is left of the timeout
    EXPECT_LE(wait, 10000U);
  }
}

TYPED_TEST(Waiting, MasterDoesNotWaitOnAClosedConnection) {
  this->master.SetTimeout(10000);
  this->transport.closed = true;
  const auto start = Clock::now();
  EXPECT_EQ(this->master.ReadHoldingRegisters(1, 0, 1).status(), Status::kTransportError);
  EXPECT_LT(MsSince(start), 2000);
}

TYPED_TEST(Waiting, PollDoesNotWaitUnlessAsked) {
  EXPECT_FALSE(this->slave.Poll(this->transport));
  EXPECT_EQ(this->transport.waits, std::vector<uint32_t>{0});
}

TYPED_TEST(Waiting, PollWaitsForARequestToStartForAsLongAsAsked) {
  const auto start = Clock::now();
  EXPECT_FALSE(this->slave.Poll(this->transport, 25));
  EXPECT_GE(MsSince(start), 25);
  EXPECT_EQ(this->transport.waits, std::vector<uint32_t>{25});

  this->transport.waits.clear();
  EXPECT_FALSE(this->slave.Poll(this->transport, kWaitForever));
  EXPECT_EQ(this->transport.waits, std::vector<uint32_t>{kWaitForever});
}

TYPED_TEST(Waiting, PollServesARequestThatHasArrived) {
  this->transport.Receive(TypeParam::Frame(1, 7, this->read_request));
  EXPECT_TRUE(this->slave.Poll(this->transport));
  ASSERT_EQ(this->transport.written.size(), 1U);
  const auto reply = TypeParam::Unframe(this->transport.written[0], core::Direction::kResponse);
  EXPECT_EQ(reply.pdu, (Bytes{0x03, 0x02, 0x00, 0x00}));
  EXPECT_EQ(this->transport.waits[0], 0U);

  // And one that arrives while it waits
  this->transport.Receive(TypeParam::Frame(1, 8, this->read_request));
  EXPECT_TRUE(this->slave.Poll(this->transport, 10000));
  EXPECT_EQ(this->transport.written.size(), 2U);
}

TYPED_TEST(Waiting, PollGivesAStartedRequestTimeToArrive) {
  Bytes frame = TypeParam::Frame(1, 7, this->read_request);
  frame.resize(frame.size() / 2);
  this->transport.Receive(frame);
  const auto start = Clock::now();
  EXPECT_FALSE(this->slave.Poll(this->transport));  // the rest never comes
  EXPECT_GE(MsSince(start), 99);
  EXPECT_TRUE(this->transport.written.empty());

  // No wait for the start of the request, then up to 100 ms for the rest of it
  ASSERT_GE(this->transport.waits.size(), 2U);
  EXPECT_EQ(this->transport.waits[0], 0U);
  for (size_t i = 1; i < this->transport.waits.size(); ++i) {
    EXPECT_GT(this->transport.waits[i], 0U);
    EXPECT_LE(this->transport.waits[i], 100U);
  }
}

TYPED_TEST(Waiting, ProcessIncomingFrameWaitsForItsTimeout) {
  const auto start = Clock::now();
  EXPECT_FALSE(this->slave.ProcessIncomingFrame(this->transport, 30));
  EXPECT_GE(MsSince(start), 29);
  ASSERT_FALSE(this->transport.waits.empty());
  EXPECT_LE(this->transport.waits.size(), 2U);
  EXPECT_GE(this->transport.waits[0], 29U);
  EXPECT_LE(this->transport.waits[0], 30U);

  this->transport.waits.clear();
  EXPECT_FALSE(this->slave.ProcessIncomingFrame(this->transport, 0));  // 0 = no limit
  EXPECT_EQ(this->transport.waits, std::vector<uint32_t>{kWaitForever});
}

// A busy machine can take longer between two reads of a frame than the frame is given. What has arrived is used
// all the same: only a frame whose rest is not there has come too late.
TYPED_TEST(Waiting, AResponseThatHasArrivedIsNotATimeoutHoweverLateItIsRead) {
  this->AnswerWith({0x03, 0x02, 0x12, 0x34});
  this->transport.chunk = 3;     // the response comes out of the transport in pieces,
  this->transport.slow_ms = 60;  // and the first of them takes longer than the whole response is given
  this->master.SetTimeout(20);
  EXPECT_EQ(this->master.ReadHoldingRegisters(1, 0, 1), std::vector<uint16_t>{0x1234});

  // The next exchange finds nothing left over
  this->transport.slow_ms = 60;
  EXPECT_EQ(this->master.ReadHoldingRegisters(1, 0, 1), std::vector<uint16_t>{0x1234});
}

TYPED_TEST(Waiting, ARequestThatHasArrivedIsServedHoweverLateItIsRead) {
  this->transport.Receive(TypeParam::Frame(1, 7, this->read_request));
  this->transport.chunk = 3;
  this->transport.slow_ms = 60;
  EXPECT_TRUE(this->slave.ProcessIncomingFrame(this->transport, 20));
  ASSERT_EQ(this->transport.written.size(), 1U);
  const auto reply = TypeParam::Unframe(this->transport.written[0], core::Direction::kResponse);
  EXPECT_EQ(reply.pdu, (Bytes{0x03, 0x02, 0x00, 0x00}));

  // Nothing of it is left behind for the next call to stumble over
  this->transport.Receive(TypeParam::Frame(1, 8, this->read_request));
  EXPECT_TRUE(this->slave.Poll(this->transport));
  EXPECT_EQ(this->transport.written.size(), 2U);
}

TYPED_TEST(Waiting, HalfAFrameIsStillTooLateHoweverItIsRead) {
  Bytes frame = TypeParam::Frame(1, 7, this->read_request);
  frame.resize(frame.size() / 2);
  this->transport.Receive(frame);
  this->transport.chunk = 3;
  this->transport.slow_ms = 60;
  EXPECT_FALSE(this->slave.ProcessIncomingFrame(this->transport, 20));
  EXPECT_TRUE(this->transport.written.empty());

  // And for a master: half a response, then nothing
  this->transport.on_write = [this](const Bytes &request) {
    const auto message = TypeParam::Unframe(request, core::Direction::kRequest);
    Bytes half = TypeParam::Frame(message.unit_id, message.transaction_id, {0x03, 0x02, 0x12, 0x34});
    half.resize(half.size() / 2);
    this->transport.Receive(half);
  };
  this->transport.slow_ms = 60;
  this->master.SetTimeout(20);
  EXPECT_EQ(this->master.ReadHoldingRegisters(1, 0, 1).status(), Status::kTimeout);
}

TYPED_TEST(Waiting, SlaveDoesNotWaitOnAClosedConnection) {
  this->transport.closed = true;
  const auto start = Clock::now();
  EXPECT_FALSE(this->slave.Poll(this->transport, 10000));
  EXPECT_FALSE(this->slave.ProcessIncomingFrame(this->transport, 10000));
  EXPECT_LT(MsSince(start), 2000);
}

// --- PollingTransport: the fallback for transports with nothing to wait on ---------------------------------------

TEST(PollingTransport, ReturnsWhatHasArrivedWithoutWaiting) {
  CountingTransport transport;
  uint8_t buffer[8];
  const auto start = Clock::now();
  EXPECT_EQ(transport.Read(buffer, 10000), 3);
  EXPECT_EQ(buffer[2], 3);
  EXPECT_EQ(transport.asked, 1);
  EXPECT_LT(MsSince(start), 2000);
}

TEST(PollingTransport, AsksOnceWhenToldNotToWait) {
  CountingTransport transport;
  transport.ready_at = 2;
  uint8_t buffer[8];
  EXPECT_EQ(transport.Read(buffer, 0), 0);
  EXPECT_EQ(transport.asked, 1);
  EXPECT_EQ(transport.Read(buffer, 0), 3);
}

TEST(PollingTransport, GivesUpWhenTheTimeIsOver) {
  CountingTransport transport;
  transport.ready_at = 1000000;
  uint8_t buffer[8];
  const auto start = Clock::now();
  EXPECT_EQ(transport.Read(buffer, 20), 0);
  EXPECT_GE(MsSince(start), 20);
  EXPECT_GT(transport.asked, 1);
}

TEST(PollingTransport, ReturnsBytesThatArriveWhileItWaits) {
  CountingTransport transport;
  transport.ready_at = 4;
  uint8_t buffer[8];
  EXPECT_EQ(transport.Read(buffer, 10000), 3);
  EXPECT_EQ(transport.asked, 4);

  transport.asked = 0;
  EXPECT_EQ(transport.Read(buffer, kWaitForever), 3);
  EXPECT_EQ(transport.asked, 4);
}

TEST(PollingTransport, ReportsFailureAtOnce) {
  CountingTransport transport;
  transport.result = -1;
  uint8_t buffer[8];
  EXPECT_EQ(transport.Read(buffer, 10000), -1);
  EXPECT_EQ(transport.Read(buffer, kWaitForever), -1);
  EXPECT_EQ(transport.Read(buffer, 0), -1);
  EXPECT_EQ(transport.asked, 3);
}
