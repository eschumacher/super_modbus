// Wide registers: 32 bits at one address, as in Enron (Daniel) Modbus. What goes over the wire, on every framing.
#include <array>
#include <cstdint>
#include <gtest/gtest.h>
#include <map>
#include <vector>
#include "array_model.hpp"
#include "super_modbus/core/core.hpp"

using namespace supermb;        // NOLINT(google-build-using-namespace)
using namespace supermb::core;  // NOLINT(google-build-using-namespace)

namespace {

using Bytes = std::vector<uint8_t>;

/** @brief A flow computer as Enron laid it out: 3001 on of 16 bits, 5001 on integers and 7001 on floats of 32. */
class FlowComputer final : public DataModel {
 public:
  std::map<uint16_t, uint16_t> narrow{{3001, 7}, {3002, 8}};
  std::map<uint16_t, uint32_t> wide{{5001, 100000}, {5002, 0xFFFFFFFF}, {7001, FloatToBits(2000.0F)}, {7002, 0}};
  std::map<uint16_t, uint32_t> wide_input{{7021, 0x476C4A00}};
  WordOrder word_order{WordOrder::HighWordFirst};
  int asked{0};

  bool IsWideHoldingRegister(uint16_t address) override {
    ++asked;
    return address >= 5001 && address < 8000;
  }
  bool IsWideInputRegister(uint16_t address) override { return address >= 5001 && address < 8000; }
  ExceptionCode ReadHoldingRegisters(uint16_t address, MutableRegisterView out) override {
    for (uint16_t i = 0; i < out.size(); ++i) {
      const auto found = narrow.find(static_cast<uint16_t>(address + i));
      if (found == narrow.end()) {
        return ExceptionCode::kIllegalDataAddress;
      }
      out.Set(i, found->second);
    }
    return ExceptionCode::kNone;
  }
  ExceptionCode WriteHoldingRegisters(uint16_t address, RegisterView values) override {
    for (uint16_t i = 0; i < values.size(); ++i) {
      if (narrow.count(static_cast<uint16_t>(address + i)) == 0) {
        return ExceptionCode::kIllegalDataAddress;
      }
    }
    for (uint16_t i = 0; i < values.size(); ++i) {
      narrow[static_cast<uint16_t>(address + i)] = values[i];
    }
    return ExceptionCode::kNone;
  }
  ExceptionCode ReadWideHoldingRegisters(uint16_t address, MutableWideRegisterView out) override {
    return Read(wide, address, out);
  }
  ExceptionCode ReadWideInputRegisters(uint16_t address, MutableWideRegisterView out) override {
    return Read(wide_input, address, out);
  }
  ExceptionCode WriteWideHoldingRegisters(uint16_t address, WideRegisterView values) override {
    for (uint16_t i = 0; i < values.size(); ++i) {
      if (wide.count(static_cast<uint16_t>(address + i)) == 0) {
        return ExceptionCode::kIllegalDataAddress;
      }
    }
    for (uint16_t i = 0; i < values.size(); ++i) {
      wide[static_cast<uint16_t>(address + i)] = values.Get(i, word_order);
    }
    return ExceptionCode::kNone;
  }

 private:
  ExceptionCode Read(const std::map<uint16_t, uint32_t> &from, uint16_t address, MutableWideRegisterView out) const {
    for (uint16_t i = 0; i < out.size(); ++i) {
      const auto found = from.find(static_cast<uint16_t>(address + i));
      if (found == from.end()) {
        return ExceptionCode::kIllegalDataAddress;
      }
      out.Set(i, found->second, word_order);
    }
    return ExceptionCode::kNone;
  }
};

class WideServer : public ::testing::Test {
 protected:
  Bytes Answer(const Bytes &pdu) {
    Bytes response(kMaxPduSize);
    response.resize(server.ProcessPdu(model, pdu, response));
    return response;
  }
  FlowComputer model;
  Server server;
};

}  // namespace

TEST_F(WideServer, SendsFourBytesForEveryValueAskedFor) {
  // 0x1389 is 5001, 0x1B59 is 7001: the register number is the address
  EXPECT_EQ(Answer({0x03, 0x13, 0x89, 0x00, 0x02}),
            (Bytes{0x03, 0x08, 0x00, 0x01, 0x86, 0xA0, 0xFF, 0xFF, 0xFF, 0xFF}));
  EXPECT_EQ(Answer({0x03, 0x1B, 0x59, 0x00, 0x01}), (Bytes{0x03, 0x04, 0x44, 0xFA, 0x00, 0x00}));
  EXPECT_EQ(Answer({0x04, 0x1B, 0x6D, 0x00, 0x01}), (Bytes{0x04, 0x04, 0x47, 0x6C, 0x4A, 0x00}));
  // Registers of 16 bits in the same device are as ever
  EXPECT_EQ(Answer({0x03, 0x0B, 0xB9, 0x00, 0x02}), (Bytes{0x03, 0x04, 0x00, 0x07, 0x00, 0x08}));
}

TEST_F(WideServer, TakesFourBytesForEveryValueWritten) {
  EXPECT_EQ(Answer({0x06, 0x1B, 0x5A, 0x3F, 0x80, 0x00, 0x00}), (Bytes{0x06, 0x1B, 0x5A, 0x3F, 0x80, 0x00, 0x00}));
  EXPECT_EQ(model.wide[7002], FloatToBits(1.0F));
  EXPECT_EQ(Answer({0x10, 0x13, 0x89, 0x00, 0x02, 0x08, 0, 0, 0, 1, 0x80, 0, 0, 2}),
            (Bytes{0x10, 0x13, 0x89, 0x00, 0x02}));
  EXPECT_EQ(model.wide[5001], 1U);
  EXPECT_EQ(model.wide[5002], 0x80000002U);
  EXPECT_EQ(Answer({0x06, 0x0B, 0xB9, 0x12, 0x34}), (Bytes{0x06, 0x0B, 0xB9, 0x12, 0x34}));
  EXPECT_EQ(model.narrow[3001], 0x1234);
}

TEST_F(WideServer, RefusesWhatDoesNotFitWithoutChangingAnything) {
  const auto before = model.wide;
  EXPECT_EQ(Answer({0x06, 0x1B, 0x59, 0x12, 0x34}), (Bytes{0x86, 0x03}));                                // half a value
  EXPECT_EQ(Answer({0x06, 0x1B, 0x59, 0x12, 0x34, 0x56}), (Bytes{0x86, 0x03}));                          // cut short
  EXPECT_EQ(Answer({0x06, 0x1B, 0x59, 1, 2, 3, 4, 5}), (Bytes{0x86, 0x03}));                             // too long
  EXPECT_EQ(Answer({0x10, 0x13, 0x89, 0x00, 0x02, 0x04, 0, 0, 0, 1}), (Bytes{0x90, 0x03}));              // two halves
  EXPECT_EQ(Answer({0x10, 0x13, 0x89, 0x00, 0x01, 0x04, 0, 0, 0}), (Bytes{0x90, 0x03}));                 // cut short
  EXPECT_EQ(Answer({0x10, 0x13, 0x8A, 0x00, 0x02, 0x08, 0, 0, 0, 1, 0, 0, 0, 2}), (Bytes{0x90, 0x02}));  // 5003
  EXPECT_EQ(Answer({0x03, 0x13, 0x8A, 0x00, 0x02}), (Bytes{0x83, 0x02}));
  EXPECT_EQ(Answer({0x03, 0x13, 0x89, 0x00, 0x00}), (Bytes{0x83, 0x03}));
  EXPECT_EQ(Answer({0x03, 0x13, 0x89, 0x00, 63}), (Bytes{0x83, 0x03}));  // 252 bytes do not fit
  EXPECT_EQ(Answer({0x04, 0x13, 0x89, 0x00, 63}), (Bytes{0x84, 0x03}));
  EXPECT_EQ(Answer({0x10, 0x13, 0x89, 0x00, 62, 248}), (Bytes{0x90, 0x03}));
  // Mask write and read/write know 16-bit registers only
  EXPECT_EQ(Answer({0x16, 0x13, 0x89, 0x00, 0x00, 0xFF, 0xFF}), (Bytes{0x96, 0x02}));
  EXPECT_EQ(Answer({0x17, 0x13, 0x89, 0x00, 0x01, 0x13, 0x89, 0x00, 0x01, 0x02, 0x00, 0x01}), (Bytes{0x97, 0x02}));
  EXPECT_EQ(model.wide, before);
}

TEST_F(WideServer, AsManyAsFit) {
  for (uint16_t i = 0; i < 62; ++i) {
    model.wide[static_cast<uint16_t>(6000 + i)] = 0x01020304U * i;
  }
  const Bytes read = Answer({0x03, 0x17, 0x70, 0x00, 62});
  ASSERT_EQ(read.size(), 250U);
  EXPECT_EQ(read[1], 248);
  Bytes write{0x10, 0x17, 0x70, 0x00, 61, 244};
  write.resize(6 + 244, 0x11);
  EXPECT_EQ(Answer(write), (Bytes{0x10, 0x17, 0x70, 0x00, 61}));
  EXPECT_EQ(model.wide[6060], 0x11111111U);
}

TEST_F(WideServer, AModelThatOnlySaysItHasThemAnswersIllegalFunction) {
  class Unfinished final : public DataModel {
   public:
    bool IsWideHoldingRegister(uint16_t /*address*/) override { return true; }
    bool IsWideInputRegister(uint16_t /*address*/) override { return true; }
  } unfinished;
  Bytes response(kMaxPduSize);
  for (const Bytes &request : {Bytes{0x03, 0, 1, 0, 1}, Bytes{0x04, 0, 1, 0, 1}, Bytes{0x06, 0, 1, 0, 0, 0, 1},
                               Bytes{0x10, 0, 1, 0, 1, 4, 0, 0, 0, 1}}) {
    ASSERT_EQ(server.ProcessPdu(unfinished, request, response), 2U);
    EXPECT_EQ(response[0], request[0] | 0x80);
    EXPECT_EQ(response[1], 0x01);
  }
}

// The frames printed at simplymodbus.ca (learn-enron-fc03.html and learn-enron-fc06.html), CRC included
TEST(WideFrames, PublishedExamples) {
  Client<RtuFraming> client;
  uint8_t tx[RtuFraming::kMaxAduSize];
  const auto sent = [&](const Request &request) {
    const Started started = client.Start(request, tx, 0);
    return Bytes(tx, tx + started.size);
  };
  Reply reply;

  EXPECT_EQ(sent(Request::ReadWideHoldingRegisters(17, 7021, 1)),
            (Bytes{0x11, 0x03, 0x1B, 0x6D, 0x00, 0x01, 0x11, 0xA3}));
  const Bytes read{0x11, 0x03, 0x04, 0x47, 0x6C, 0x4A, 0x00, 0x08, 0x3B};
  ByteView in(read);
  ASSERT_TRUE(client.Poll(in, 0, reply));
  ASSERT_EQ(reply.status, Status::kOk);
  ASSERT_EQ(reply.WideRegisters().size(), 1U);
  EXPECT_EQ(reply.WideRegisters()[0], 0x476C4A00U);
  EXPECT_EQ(reply.WideRegisters().GetFloat(0), 60490.0F);

  const Bytes write{0x11, 0x06, 0x1B, 0x59, 0x44, 0xFA, 0x00, 0x00, 0xCD, 0xEC};
  EXPECT_EQ(sent(Request::WriteSingleWideRegister(17, 7001, FloatToBits(2000.0F))), write);
  in = write;
  ASSERT_TRUE(client.Poll(in, 0, reply));
  EXPECT_EQ(reply.status, Status::kOk);
  EXPECT_TRUE(in.empty());
}

namespace {

template <typename Framing>
class Wide : public ::testing::Test {
 public:
  /** @brief Send `request` to the server, one byte at a time, and return how it ended. */
  Reply Exchange(const Request &request) {
    uint8_t tx[Framing::kMaxAduSize];
    const Started started = client.Start(request, tx, 0);
    EXPECT_EQ(started.status, Status::kPending);
    response.assign(Framing::kMaxAduSize, 0);
    size_t size = 0;
    for (size_t i = 0; i < started.size; ++i) {
      EXPECT_EQ(size, 0U) << "answered before the request was complete";
      ByteView in(tx + i, 1);
      size = server.Process(in, response);
    }
    EXPECT_GT(size, 0U) << "a complete request was not answered";
    response.resize(size);
    Reply reply;
    for (size_t i = 0; i < size; ++i) {
      ByteView in(&response[i], 1);
      const bool ended = client.Poll(in, 0, reply);
      EXPECT_EQ(ended, i + 1 == size);
    }
    return reply;
  }

  FlowComputer model;
  ServerSession<Framing> server{model, 1};
  Client<Framing> client;
  Bytes response;
};

using Framings = ::testing::Types<RtuFraming, AsciiFraming, MbapFraming>;
TYPED_TEST_SUITE(Wide, Framings);

}  // namespace

TYPED_TEST(Wide, ReadsAndWrites) {
  const std::array<uint32_t, 2> values{123456789, 42};
  EXPECT_EQ(this->Exchange(Request::WriteMultipleWideRegisters(1, 5001, values)).status, Status::kOk);
  EXPECT_EQ(this->Exchange(Request::WriteSingleWideRegister(1, 7001, FloatToBits(-0.5F))).status, Status::kOk);
  // A write of 16 bits between them: how long it is depends on the address alone
  EXPECT_EQ(this->Exchange(Request::WriteSingleRegister(1, 3001, 0xBEEF)).status, Status::kOk);
  EXPECT_EQ(this->Exchange(Request::WriteSingleWideRegister(1, 7002, 9)).status, Status::kOk);
  EXPECT_EQ(this->model.narrow[3001], 0xBEEF);

  const Reply integers = this->Exchange(Request::ReadWideHoldingRegisters(1, 5001, 2));
  ASSERT_EQ(integers.WideRegisters().size(), 2U);
  EXPECT_EQ(integers.WideRegisters()[0], 123456789U);
  EXPECT_EQ(integers.WideRegisters()[1], 42U);
  EXPECT_EQ(integers.Data().size(), 8U);
  EXPECT_EQ(integers.Registers().size(), 0U);
  const Reply floats = this->Exchange(Request::ReadWideHoldingRegisters(1, 7001, 1));
  ASSERT_EQ(floats.WideRegisters().size(), 1U);
  EXPECT_EQ(floats.WideRegisters().GetFloat(0), -0.5F);
  EXPECT_EQ(this->Exchange(Request::ReadWideInputRegisters(1, 7021, 1)).WideRegisters()[0], 0x476C4A00U);
}

TYPED_TEST(Wide, WordOrder) {
  this->model.word_order = WordOrder::LowWordFirst;
  const std::array<uint32_t, 1> one{0x11223344};
  EXPECT_EQ(this->Exchange(Request::WriteSingleWideRegister(1, 5001, 0xAABBCCDD, WordOrder::LowWordFirst)).status,
            Status::kOk);
  EXPECT_EQ(this->Exchange(Request::WriteMultipleWideRegisters(1, 5002, one, WordOrder::LowWordFirst)).status,
            Status::kOk);
  EXPECT_EQ(this->model.wide[5001], 0xAABBCCDDU);
  EXPECT_EQ(this->model.wide[5002], 0x11223344U);
  const Reply reply = this->Exchange(Request::ReadWideHoldingRegisters(1, 5001, 2));
  ASSERT_EQ(reply.WideRegisters().size(), 2U);
  EXPECT_EQ(reply.WideRegisters().Get(0, WordOrder::LowWordFirst), 0xAABBCCDDU);
  EXPECT_EQ(reply.WideRegisters().Get(0), 0xCCDDAABBU);
}

TYPED_TEST(Wide, AWriteThatIsRefusedEndsWithItsException) {
  const Reply reply = this->Exchange(Request::WriteSingleWideRegister(1, 7900, 1));
  EXPECT_EQ(reply.status, Status::kException);
  EXPECT_EQ(reply.exception, ExceptionCode::kIllegalDataAddress);
  // An answer of 16 bits to a value of 32, or the other way round, is no answer
  uint8_t tx[TypeParam::kMaxAduSize];
  const Started started = this->client.Start(Request::ReadWideHoldingRegisters(1, 5001, 1), tx, 0);
  Bytes frame(TypeParam::kMaxAduSize);
  const Bytes narrow{0x03, 0x02, 0x00, 0x01};
  frame.resize(TypeParam::Encode(Adu(1, started.id, narrow), frame));
  ByteView in(frame);
  Reply wrong;
  ASSERT_TRUE(this->client.Poll(in, 0, wrong));
  EXPECT_EQ(wrong.status, Status::kMalformedResponse);
  EXPECT_EQ(wrong.WideRegisters().size(), 0U);
}

TYPED_TEST(Wide, LimitsAreCheckedBeforeSending) {
  uint8_t tx[TypeParam::kMaxAduSize];
  const std::vector<uint32_t> values(62);
  for (const Request &request :
       {Request::ReadWideHoldingRegisters(1, 5001, 0), Request::ReadWideHoldingRegisters(1, 5001, 63),
        Request::ReadWideInputRegisters(1, 0xFFFF, 2), Request::WriteMultipleWideRegisters(1, 5001, values),
        Request::WriteMultipleWideRegisters(1, 5001, Span<const uint32_t>())}) {
    EXPECT_EQ(this->client.Start(request, tx, 0).status, Status::kInvalidArgument);
  }
  EXPECT_GT(this->client.Start(Request::ReadWideHoldingRegisters(1, 5001, 62), tx, 0).size, 0U);
  this->client.Reset();
  EXPECT_GT(
      this->client.Start(Request::WriteMultipleWideRegisters(1, 5001, Span<const uint32_t>(values.data(), 61)), tx, 0)
          .size,
      0U);
  // And a buffer that is too small for the frame
  uint8_t small[8];
  this->client.Reset();
  EXPECT_EQ(this->client.Start(Request::WriteSingleWideRegister(1, 5001, 1), small, 0).status,
            Status::kInvalidArgument);
}

// An RTU frame does not say how long it is, so these are where wide writes could go wrong

TEST(WideRtu, AValueThatLooksLikeAChecksumIsReadWhole) {
  // The last two bytes are the CRC that a write of 16 bits (0x44FA) would have had here: 7001 is wide, so it is a
  // value all the same
  Bytes shorter(RtuFraming::kMaxAduSize);
  const Bytes narrow_write{0x06, 0x1B, 0x59, 0x44, 0xFA};
  shorter.resize(RtuFraming::Encode(Adu(1, 0, narrow_write), shorter));
  ASSERT_EQ(shorter.size(), 8U);
  const uint32_t value = 0x44FA0000U | static_cast<uint32_t>(shorter[6]) << 8 | shorter[7];

  FlowComputer model;
  ServerSession<RtuFraming> server(model, 1);
  Client<RtuFraming> client;
  uint8_t tx[RtuFraming::kMaxAduSize];
  uint8_t rx[RtuFraming::kMaxAduSize];
  const Started started = client.Start(Request::WriteSingleWideRegister(1, 7001, value), tx, 0);
  ASSERT_EQ(started.size, 10U);
  ByteView in(tx, started.size);
  const size_t size = server.Process(in, rx);
  ASSERT_EQ(size, 10U);
  EXPECT_EQ(model.wide[7001], value);
  Reply reply;
  in = ByteView(rx, size);
  ASSERT_TRUE(client.Poll(in, 0, reply));
  EXPECT_EQ(reply.status, Status::kOk);
}

TEST(WideRtu, EveryUnitHasItsOwnWideRegisters) {
  FlowComputer flow;
  test::ArrayModel plain;  // 200 registers of 16 bits
  UnitTable<2> units;
  ASSERT_TRUE(units.Add(1, plain));
  ASSERT_TRUE(units.Add(2, flow));
  ServerSession<RtuFraming> original(units);
  ServerSession<RtuFraming> server(original);  // a copy asks about its own units
  uint8_t tx[RtuFraming::kMaxAduSize];
  uint8_t rx[RtuFraming::kMaxAduSize];
  const auto serve = [&](const Request &request) {
    Client<RtuFraming> client;
    ByteView in(tx, client.Start(request, tx, 0).size);
    return server.Process(in, rx);
  };
  EXPECT_EQ(serve(Request::WriteSingleRegister(1, 100, 5)), 8U);
  EXPECT_EQ(serve(Request::WriteSingleWideRegister(2, 5001, 6)), 10U);
  EXPECT_EQ(plain.holding[100], 5);
  EXPECT_EQ(flow.wide[5001], 6U);

  // A broadcast is as long as any unit takes it to be
  EXPECT_EQ(serve(Request::WriteSingleWideRegister(0, 5001, 7)), 0U);
  EXPECT_EQ(flow.wide[5001], 7U);
  EXPECT_EQ(serve(Request::WriteSingleRegister(0, 101, 8)), 0U);
  EXPECT_EQ(plain.holding[101], 8);
  EXPECT_EQ(server.Counters().broadcasts, 2U);
  EXPECT_EQ(server.Counters().bad_frames, 0U);
}

TEST(WideRtu, NoiseAroundAWideWriteCostsNothingElse) {
  FlowComputer model;
  ServerSession<RtuFraming> server(model, 1);
  Client<RtuFraming> client;
  uint8_t tx[RtuFraming::kMaxAduSize];
  uint8_t rx[RtuFraming::kMaxAduSize];
  const Started started = client.Start(Request::WriteSingleWideRegister(1, 5001, 77), tx, 0);
  Bytes line{0x01, 0x06, 0x13};  // a write that was cut short
  line.insert(line.end(), tx, tx + started.size);
  line.insert(line.end(), tx, tx + started.size);
  ByteView in(line);
  // What is left of the first could be the start of a longer frame, until the line has gone quiet
  EXPECT_EQ(server.Process(in, rx), 0U);
  EXPECT_EQ(server.NotifyIdle(rx), 10U);
  EXPECT_EQ(server.NotifyIdle(rx), 10U);
  EXPECT_EQ(server.NotifyIdle(rx), 0U);
  EXPECT_EQ(model.wide[5001], 77U);
  EXPECT_EQ(server.Counters().requests, 2U);
}

TEST(WideRtu, APduOfYourOwnIsRecognizedToo) {
  Client<RtuFraming> client;
  uint8_t tx[RtuFraming::kMaxAduSize];
  const Bytes pdu{0x06, 0x1B, 0x59, 1, 2, 3, 4};
  const Started started = client.Start(Request::Pdu(1, pdu, ReplyKind::kEcho), tx, 0);
  ASSERT_EQ(started.size, 10U);
  Reply reply;
  ByteView in(tx, started.size);
  ASSERT_TRUE(client.Poll(in, 0, reply));
  EXPECT_EQ(reply.status, Status::kOk);
  // The next request is an ordinary one again
  const Started next = client.Start(Request::WriteSingleRegister(1, 1, 2), tx, 0);
  in = ByteView(tx, next.size);
  ASSERT_TRUE(client.Poll(in, 0, reply));
  EXPECT_EQ(reply.status, Status::kOk);
}

TEST(WideRtu, AModelIsAskedOncePerRequest) {
  FlowComputer model;
  Server server;
  Bytes response(kMaxPduSize);
  (void)server.ProcessPdu(model, Bytes{0x03, 0x0B, 0xB9, 0x00, 0x02}, response);
  EXPECT_EQ(model.asked, 1);  // for the first address, not for each
}
