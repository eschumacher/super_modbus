#include <algorithm>
#include <array>
#include <cstdint>
#include <gtest/gtest.h>
#include <random>
#include <vector>
#include "super_modbus/core/core.hpp"

using namespace supermb;        // NOLINT(google-build-using-namespace)
using namespace supermb::core;  // NOLINT(google-build-using-namespace)

namespace {

using Bytes = std::vector<uint8_t>;

/** @brief A model backed by plain arrays, as an application would write it. */
class ArrayModel : public DataModel {
 public:
  std::array<uint16_t, 200> holding{};
  std::array<uint16_t, 200> input{};
  std::array<bool, 3000> coils{};
  std::vector<uint16_t> fifo;
  std::vector<uint16_t> file;
  int writes = 0;

  ExceptionCode ReadHoldingRegisters(uint16_t address, MutableRegisterView out) override {
    return Read(holding, address, out);
  }
  ExceptionCode ReadInputRegisters(uint16_t address, MutableRegisterView out) override {
    return Read(input, address, out);
  }
  ExceptionCode ReadCoils(uint16_t address, MutableBitView out) override { return Read(coils, address, out); }
  ExceptionCode ReadDiscreteInputs(uint16_t address, MutableBitView out) override { return Read(coils, address, out); }
  ExceptionCode WriteHoldingRegisters(uint16_t address, RegisterView in) override {
    ++writes;
    return Write(holding, address, in);
  }
  ExceptionCode WriteCoils(uint16_t address, BitView in) override {
    ++writes;
    return Write(coils, address, in);
  }
  ExceptionCode ReadFifo(uint16_t /*address*/, MutableRegisterView out, uint16_t &count) override {
    count = static_cast<uint16_t>(fifo.size());
    for (size_t i = 0; i < std::min<size_t>(fifo.size(), out.size()); ++i) {
      out.Set(i, fifo[i]);
    }
    return ExceptionCode::kNone;
  }
  ExceptionCode ReadFileRecord(uint16_t /*file*/, uint16_t record, MutableRegisterView out) override {
    return Read(file, record, out);
  }
  ExceptionCode WriteFileRecord(uint16_t /*file*/, uint16_t record, RegisterView in) override {
    ++writes;
    return Write(file, record, in);
  }
  ExceptionCode ReadExceptionStatus(uint8_t &status) override {
    status = 0x6D;
    return ExceptionCode::kNone;
  }
  ExceptionCode ReportServerId(ByteSpan out, size_t &size) override {
    out[0] = 0x2A;
    out[1] = 0xFF;
    size = 2;
    return ExceptionCode::kNone;
  }
  ExceptionCode HandleCustom(uint8_t function_code, ByteView request, ByteSpan out, size_t &size) override {
    if (function_code != 0x41) {
      return ExceptionCode::kIllegalFunction;
    }
    std::reverse_copy(request.begin(), request.end(), out.begin());
    size = request.size();
    return ExceptionCode::kNone;
  }

 private:
  template <typename Store, typename View>
  static ExceptionCode Read(const Store &store, size_t address, View &out) {
    if (address + out.size() > store.size()) {
      return ExceptionCode::kIllegalDataAddress;
    }
    for (size_t i = 0; i < out.size(); ++i) {
      out.Set(i, store[address + i]);
    }
    return ExceptionCode::kNone;
  }
  template <typename Store, typename View>
  static ExceptionCode Write(Store &store, size_t address, const View &in) {
    if (address + in.size() > store.size()) {
      return ExceptionCode::kIllegalDataAddress;
    }
    for (size_t i = 0; i < in.size(); ++i) {
      store[address + i] = in[i];
    }
    return ExceptionCode::kNone;
  }
};

class CoreServer : public ::testing::Test {
 protected:
  Bytes Request(const Bytes &pdu) {
    Bytes response(kMaxPduSize);
    response.resize(server.ProcessPdu(model, pdu, response));
    return response;
  }

  ArrayModel model;
  Server server;
};

}  // namespace

// The request/response pairs below are the worked examples of the Modbus Application Protocol Specification V1.1b3

TEST_F(CoreServer, SpecificationExamples_Bits) {
  const std::array<uint8_t, 3> pattern{0xCD, 0x6B, 0x05};
  for (size_t i = 0; i < 19; ++i) {
    model.coils[19 + i] = ((pattern[i / 8] >> (i % 8)) & 1) != 0;
  }
  EXPECT_EQ(Request({0x01, 0x00, 0x13, 0x00, 0x13}), (Bytes{0x01, 0x03, 0xCD, 0x6B, 0x05}));
  EXPECT_EQ(Request({0x05, 0x00, 0xAC, 0xFF, 0x00}), (Bytes{0x05, 0x00, 0xAC, 0xFF, 0x00}));
  EXPECT_TRUE(model.coils[0xAC]);
  EXPECT_EQ(Request({0x0F, 0x00, 0x13, 0x00, 0x0A, 0x02, 0xCD, 0x01}), (Bytes{0x0F, 0x00, 0x13, 0x00, 0x0A}));
  EXPECT_EQ(Request({0x02, 0x00, 0x13, 0x00, 0x0A}), (Bytes{0x02, 0x02, 0xCD, 0x01}));
}

TEST_F(CoreServer, SpecificationExamples_Registers) {
  model.holding[107] = 0x022B;
  model.holding[109] = 0x0064;
  model.input[8] = 0x000A;
  EXPECT_EQ(Request({0x03, 0x00, 0x6B, 0x00, 0x03}), (Bytes{0x03, 0x06, 0x02, 0x2B, 0x00, 0x00, 0x00, 0x64}));
  EXPECT_EQ(Request({0x04, 0x00, 0x08, 0x00, 0x01}), (Bytes{0x04, 0x02, 0x00, 0x0A}));
  EXPECT_EQ(Request({0x06, 0x00, 0x01, 0x00, 0x03}), (Bytes{0x06, 0x00, 0x01, 0x00, 0x03}));
  EXPECT_EQ(model.holding[1], 3);
  EXPECT_EQ(Request({0x10, 0x00, 0x01, 0x00, 0x02, 0x04, 0x00, 0x0A, 0x01, 0x02}),
            (Bytes{0x10, 0x00, 0x01, 0x00, 0x02}));
  EXPECT_EQ(model.holding[1], 0x000A);
  EXPECT_EQ(model.holding[2], 0x0102);

  model.holding[4] = 0x0012;
  EXPECT_EQ(Request({0x16, 0x00, 0x04, 0x00, 0xF2, 0x00, 0x25}), (Bytes{0x16, 0x00, 0x04, 0x00, 0xF2, 0x00, 0x25}));
  EXPECT_EQ(model.holding[4], 0x0017);
}

TEST_F(CoreServer, SpecificationExamples_Serial) {
  EXPECT_EQ(Request({0x07}), (Bytes{0x07, 0x6D}));
  EXPECT_EQ(Request({0x08, 0x00, 0x00, 0xA5, 0x37}), (Bytes{0x08, 0x00, 0x00, 0xA5, 0x37}));
  EXPECT_EQ(Request({0x11}), (Bytes{0x11, 0x02, 0x2A, 0xFF}));
  EXPECT_EQ(Request({0x0B}), (Bytes{0x0B, 0x00, 0x00, 0x00, 0x03}));
  EXPECT_EQ(Request({0x0C}), (Bytes{0x0C, 0x0F, 0x00, 0x00, 0x00, 0x03, 0x00, 0x05,  //
                                    0x80, 0x40, 0x80, 0x40, 0x80, 0x40, 0x80, 0x40, 0x80}));
}

TEST_F(CoreServer, SpecificationExamples_FifoAndFiles) {
  model.fifo = {0x01B8, 0x1284};
  EXPECT_EQ(Request({0x18, 0x04, 0xDE}), (Bytes{0x18, 0x00, 0x06, 0x00, 0x02, 0x01, 0xB8, 0x12, 0x84}));

  model.file.resize(20);
  model.file[1] = 0x0DFE;
  model.file[2] = 0x0020;
  model.file[9] = 0x33CD;
  model.file[10] = 0x0040;
  EXPECT_EQ(Request({0x14, 0x0E, 0x06, 0x00, 0x04, 0x00, 0x01, 0x00, 0x02, 0x06, 0x00, 0x03, 0x00, 0x09, 0x00, 0x02}),
            (Bytes{0x14, 0x0C, 0x05, 0x06, 0x0D, 0xFE, 0x00, 0x20, 0x05, 0x06, 0x33, 0xCD, 0x00, 0x40}));
  const Bytes write{0x15, 0x0D, 0x06, 0x00, 0x04, 0x00, 0x07, 0x00, 0x03, 0x06, 0xAF, 0x04, 0xBE, 0x10, 0x0D};
  EXPECT_EQ(Request(write), write);
  EXPECT_EQ(model.file[8], 0x04BE);
}

TEST_F(CoreServer, ReadWriteWritesFirst) {
  EXPECT_EQ(Request({0x17, 0x00, 0x03, 0x00, 0x02, 0x00, 0x04, 0x00, 0x01, 0x02, 0x00, 0xFF}),
            (Bytes{0x17, 0x04, 0x00, 0x00, 0x00, 0xFF}));
}

TEST_F(CoreServer, EnforcesQuantityLimits) {
  const auto read = [this](uint8_t function_code, uint16_t count) {
    return Request({function_code, 0, 0, static_cast<uint8_t>(count >> 8), static_cast<uint8_t>(count)});
  };
  EXPECT_EQ(read(3, 125).size(), 252U);
  EXPECT_EQ(read(3, 126), (Bytes{0x83, 0x03}));
  EXPECT_EQ(read(3, 200), (Bytes{0x83, 0x03}));  // the byte count would not fit in its field
  EXPECT_EQ(read(4, 0), (Bytes{0x84, 0x03}));
  EXPECT_EQ(read(1, 2000).size(), 252U);
  EXPECT_EQ(read(1, 2001), (Bytes{0x81, 0x03}));
  // Past the end of the 16-bit address space
  EXPECT_EQ(Request({0x03, 0xFF, 0xFF, 0x00, 0x02}), (Bytes{0x83, 0x02}));
}

TEST_F(CoreServer, RejectsInconsistentWritesWithoutTouchingTheModel) {
  for (const Bytes &request : {
           Bytes{0x05, 0x00, 0x01, 0x12, 0x34},                          // neither on nor off
           Bytes{0x06, 0x00, 0x01, 0x00},                                // truncated
           Bytes{0x10, 0x00, 0x01, 0x00, 0x02, 0x02, 0x00, 0x0A},        // byte count does not match quantity
           Bytes{0x10, 0x00, 0x01, 0x00, 0x02, 0x04, 0x00, 0x0A},        // truncated data
           Bytes{0x0F, 0x00, 0x01, 0x00, 0x09, 0x01, 0xFF},              // nine coils in one byte
           Bytes{0x15, 0x09, 0x07, 0x00, 0x04, 0x00, 0x07, 0x00, 0x01},  // reference type
           Bytes{0x17, 0x00, 0x03, 0x00, 0x01, 0x00, 0x04, 0x00, 0x01, 0x04, 0x00, 0xFF},
       }) {
    const Bytes response = Request(request);
    EXPECT_EQ(response, (Bytes{static_cast<uint8_t>(request[0] | 0x80), 0x03}));
  }
  EXPECT_EQ(model.writes, 0);
}

TEST_F(CoreServer, UnimplementedHandlersAnswerIllegalFunction) {
  class Empty : public DataModel {
  } empty;
  Bytes response(kMaxPduSize);
  for (const Bytes &request : {Bytes{0x03, 0, 0, 0, 1}, Bytes{0x07}, Bytes{0x18, 0, 0}, Bytes{0x41}, Bytes{0x63}}) {
    ASSERT_EQ(server.ProcessPdu(empty, request, response), 2U);
    EXPECT_EQ(response[0], request[0] | 0x80);
    EXPECT_EQ(response[1], 0x01);
  }
}

TEST_F(CoreServer, CustomFunctionCode) {
  EXPECT_EQ(Request({0x41, 0x01, 0x02, 0x03}), (Bytes{0x41, 0x03, 0x02, 0x01}));
}

TEST_F(CoreServer, OverfullFifoIsAnError) {
  model.fifo.assign(32, 1);
  EXPECT_EQ(Request({0x18, 0x00, 0x00}).size(), 2U);
}

TEST_F(CoreServer, RandomRequestsStayInBounds) {
  std::mt19937 random(3);
  model.file.resize(50);
  model.fifo = {1, 2, 3};
  // Guard bytes behind the buffer show writes past the PDU limit
  Bytes response(kMaxPduSize + 16, 0xA5);
  for (int i = 0; i < 200000; ++i) {
    Bytes request(1 + random() % (i % 8 == 0 ? kMaxPduSize : 24));
    std::generate(request.begin(), request.end(),
                  [&] { return static_cast<uint8_t>(random() % 3 == 0 ? random() : random() % 8); });
    request[0] = static_cast<uint8_t>(1 + random() % 25);
    const size_t size = server.ProcessPdu(model, request, ByteSpan(response).First(kMaxPduSize));
    ASSERT_GE(size, 1U);
    ASSERT_LE(size, kMaxPduSize);
    ASSERT_TRUE(std::all_of(response.begin() + kMaxPduSize, response.end(), [](uint8_t b) { return b == 0xA5; }));
    // Whatever is answered must be parseable by our own client
    const PduLength length =
        DeterminePduLength(Direction::kResponse, ByteView(response).First(size), ByteOrder::BigEndian);
    if (length.kind != PduLength::kUnknown) {
      ASSERT_EQ(length.kind, PduLength::kKnown);
      ASSERT_EQ(length.size, size) << "function code " << int{request[0]};
    }
  }
}

TEST(CoreServerSession, AnswersEveryRequestInOneRead) {
  ArrayModel model;
  model.holding[0] = 0x1234;
  ServerSession<MbapFraming> session(model, 1);
  Bytes stream;
  for (uint8_t id = 1; id <= 3; ++id) {
    const Bytes request{0, id, 0, 0, 0, 6, 1, 3, 0, 0, 0, 1};
    stream.insert(stream.end(), request.begin(), request.end());
  }
  ByteView in(stream);
  Bytes out(MbapFraming::kMaxAduSize);
  for (uint8_t id = 1; id <= 3; ++id) {
    const size_t size = session.Process(in, out);
    EXPECT_EQ(Bytes(out.begin(), out.begin() + static_cast<std::ptrdiff_t>(size)),
              (Bytes{0, id, 0, 0, 0, 5, 1, 3, 2, 0x12, 0x34}));
  }
  EXPECT_EQ(session.Process(in, out), 0U);
}

TEST(CoreServerSession, AddressingAndBroadcast) {
  ArrayModel model;
  ServerSession<RtuFraming> session(model, 5);
  Bytes out(RtuFraming::kMaxAduSize);
  const auto send = [&](uint8_t unit_id, const Bytes &pdu) {
    Bytes frame(RtuFraming::kMaxAduSize);
    ByteView in = ByteView(frame).First(RtuFraming::Encode(Adu(unit_id, 0, pdu), frame));
    return session.Process(in, out);
  };
  EXPECT_EQ(send(6, {0x06, 0, 1, 0, 9}), 0U);
  EXPECT_EQ(model.holding[1], 0);
  EXPECT_EQ(send(0, {0x06, 0, 1, 0, 9}), 0U);
  EXPECT_EQ(model.holding[1], 9);
  EXPECT_EQ(send(0, {0x03, 0, 1, 0, 1}), 0U);
  EXPECT_EQ(send(5, {0x03, 0, 1, 0, 1}), 7U);
}
