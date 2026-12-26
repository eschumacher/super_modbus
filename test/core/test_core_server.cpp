#include <algorithm>
#include <array>
#include <cstdint>
#include <gtest/gtest.h>
#include <random>
#include <string>
#include <vector>
#include "array_model.hpp"
#include "super_modbus/core/core.hpp"

using namespace supermb;        // NOLINT(google-build-using-namespace)
using namespace supermb::core;  // NOLINT(google-build-using-namespace)

namespace {

using supermb::test::ArrayModel;
using Bytes = std::vector<uint8_t>;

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

/** @brief A Read Device Identification response: the header, then each object with its number and length. */
Bytes DeviceIdResponse(uint8_t code, uint8_t conformity, uint8_t more_follows, uint8_t next,
                       const std::vector<std::pair<uint8_t, std::string>> &objects) {
  Bytes pdu{0x2B, 0x0E, code, conformity, more_follows, next, static_cast<uint8_t>(objects.size())};
  for (const auto &object : objects) {
    pdu.push_back(object.first);
    pdu.push_back(static_cast<uint8_t>(object.second.size()));
    pdu.insert(pdu.end(), object.second.begin(), object.second.end());
  }
  return pdu;
}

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

// --- Read Device Identification (43/14) ---

TEST_F(CoreServer, SpecificationExample_DeviceIdentification) {
  // The example of the specification, except that this server also answers requests for single objects, which
  // the conformity level says with 0x80, and that the product code's length is counted, not copied (the example
  // says 0x0D for 15 characters)
  model.identity = {{0, "Company identification"}, {1, "Product code XX"}, {2, "V2.11"}};
  EXPECT_EQ(
      Request({0x2B, 0x0E, 0x01, 0x00}),
      DeviceIdResponse(0x01, 0x81, 0x00, 0x00, {{0, "Company identification"}, {1, "Product code XX"}, {2, "V2.11"}}));
  const Bytes response = Request({0x2B, 0x0E, 0x01, 0x00});
  EXPECT_EQ(response.size(), 7U + 2 + 22 + 2 + 15 + 2 + 5);
  EXPECT_EQ(response[8], 0x16);
}

TEST_F(CoreServer, DeviceIdentificationByCategory) {
  model.identity = {{0, "Acme"}, {1, "X1"}, {2, "1.0"}, {4, "Pump"}, {6, "app"}, {0x80, "own"}, {0xFF, "last"}};
  const std::vector<std::pair<uint8_t, std::string>> basic{{0, "Acme"}, {1, "X1"}, {2, "1.0"}};
  std::vector<std::pair<uint8_t, std::string>> regular = basic;
  regular.insert(regular.end(), {{4, "Pump"}, {6, "app"}});
  std::vector<std::pair<uint8_t, std::string>> extended = regular;
  extended.insert(extended.end(), {{0x80, "own"}, {0xFF, "last"}});

  // The conformity level says what the device has, whatever is asked for
  EXPECT_EQ(Request({0x2B, 0x0E, 0x01, 0x00}), DeviceIdResponse(1, 0x83, 0, 0, basic));
  EXPECT_EQ(Request({0x2B, 0x0E, 0x02, 0x00}), DeviceIdResponse(2, 0x83, 0, 0, regular));
  EXPECT_EQ(Request({0x2B, 0x0E, 0x03, 0x00}), DeviceIdResponse(3, 0x83, 0, 0, extended));

  model.identity.erase(0x80);
  model.identity.erase(0xFF);
  EXPECT_EQ(Request({0x2B, 0x0E, 0x01, 0x00}), DeviceIdResponse(1, 0x82, 0, 0, basic));
  // Asked for more than it has, a device answers with what it has
  EXPECT_EQ(Request({0x2B, 0x0E, 0x03, 0x00}), DeviceIdResponse(3, 0x82, 0, 0, regular));

  model.identity.erase(4);
  model.identity.erase(6);
  EXPECT_EQ(Request({0x2B, 0x0E, 0x02, 0x00}), DeviceIdResponse(2, 0x81, 0, 0, basic));
  EXPECT_EQ(Request({0x2B, 0x0E, 0x03, 0x00}), DeviceIdResponse(3, 0x81, 0, 0, basic));
}

TEST_F(CoreServer, DeviceIdentificationStartsWhereAsked) {
  model.identity = {{0, "Acme"}, {1, "X1"}, {2, "1.0"}, {4, "Pump"}, {0x90, "own"}};
  EXPECT_EQ(Request({0x2B, 0x0E, 0x01, 0x01}), DeviceIdResponse(1, 0x83, 0, 0, {{1, "X1"}, {2, "1.0"}}));
  EXPECT_EQ(Request({0x2B, 0x0E, 0x01, 0x02}), DeviceIdResponse(1, 0x83, 0, 0, {{2, "1.0"}}));
  EXPECT_EQ(Request({0x2B, 0x0E, 0x02, 0x04}), DeviceIdResponse(2, 0x83, 0, 0, {{4, "Pump"}}));
  EXPECT_EQ(Request({0x2B, 0x0E, 0x03, 0x04}), DeviceIdResponse(3, 0x83, 0, 0, {{4, "Pump"}, {0x90, "own"}}));
  EXPECT_EQ(Request({0x2B, 0x0E, 0x03, 0x90}), DeviceIdResponse(3, 0x83, 0, 0, {{0x90, "own"}}));

  // An object the device does not have, or one outside the category: from the beginning
  const Bytes basic = DeviceIdResponse(1, 0x83, 0, 0, {{0, "Acme"}, {1, "X1"}, {2, "1.0"}});
  EXPECT_EQ(Request({0x2B, 0x0E, 0x01, 0x03}), basic);
  EXPECT_EQ(Request({0x2B, 0x0E, 0x01, 0x04}), basic);
  EXPECT_EQ(Request({0x2B, 0x0E, 0x01, 0x90}), basic);
  EXPECT_EQ(Request({0x2B, 0x0E, 0x01, 0x40}), basic);  // a reserved number
  EXPECT_EQ(Request({0x2B, 0x0E, 0x01, 0xFF}), basic);
  EXPECT_EQ(Request({0x2B, 0x0E, 0x02, 0x90}),
            DeviceIdResponse(2, 0x83, 0, 0, {{0, "Acme"}, {1, "X1"}, {2, "1.0"}, {4, "Pump"}}));
}

TEST_F(CoreServer, DeviceIdentificationContinuesInTheNextResponse) {
  // 6 bytes of header and 102 per object: two fit in the 252 bytes after the function code, the third does not
  model.identity = {{0, std::string(100, 'a')}, {1, std::string(100, 'b')}, {2, std::string(100, 'c')}};
  EXPECT_EQ(Request({0x2B, 0x0E, 0x01, 0x00}),
            DeviceIdResponse(1, 0x81, 0xFF, 2, {{0, std::string(100, 'a')}, {1, std::string(100, 'b')}}));
  EXPECT_EQ(Request({0x2B, 0x0E, 0x01, 0x02}), DeviceIdResponse(1, 0x81, 0x00, 0, {{2, std::string(100, 'c')}}));

  // Filled to the last byte: 6 + (2 + 120) + (2 + 122) = 252
  model.identity = {{0, std::string(120, 'a')}, {1, std::string(122, 'b')}, {2, "c"}};
  Bytes response = Request({0x2B, 0x0E, 0x01, 0x00});
  EXPECT_EQ(response.size(), kMaxPduSize);
  EXPECT_EQ(response, DeviceIdResponse(1, 0x81, 0xFF, 2, {{0, std::string(120, 'a')}, {1, std::string(122, 'b')}}));
  // One byte more and the second object waits for the next response
  model.identity[1] = std::string(123, 'b');
  response = Request({0x2B, 0x0E, 0x01, 0x00});
  EXPECT_EQ(response, DeviceIdResponse(1, 0x81, 0xFF, 1, {{0, std::string(120, 'a')}}));
  EXPECT_EQ(Request({0x2B, 0x0E, 0x01, 0x01}),
            DeviceIdResponse(1, 0x81, 0x00, 0, {{1, std::string(123, 'b')}, {2, "c"}}));
}

TEST_F(CoreServer, DeviceIdentificationObjectSizes) {
  // The longest object there can be fills a response on its own
  model.identity = {{0, std::string(kMaxDeviceIdObjectSize, 'x')}, {1, ""}, {2, "r"}};
  Bytes response = Request({0x2B, 0x0E, 0x01, 0x00});
  EXPECT_EQ(response.size(), kMaxPduSize);
  EXPECT_EQ(response, DeviceIdResponse(1, 0x81, 0xFF, 1, {{0, std::string(kMaxDeviceIdObjectSize, 'x')}}));
  // An object can be empty
  EXPECT_EQ(Request({0x2B, 0x0E, 0x01, 0x01}), DeviceIdResponse(1, 0x81, 0x00, 0, {{1, ""}, {2, "r"}}));
  EXPECT_EQ(Request({0x2B, 0x0E, 0x04, 0x01}), DeviceIdResponse(4, 0x81, 0x00, 0, {{1, ""}}));
  EXPECT_EQ(Request({0x2B, 0x0E, 0x04, 0x00}).size(), kMaxPduSize);

  // One that could never be sent is the device's fault, not the client's
  model.identity[0] = std::string(kMaxDeviceIdObjectSize + 1, 'x');
  EXPECT_EQ(Request({0x2B, 0x0E, 0x01, 0x00}), (Bytes{0xAB, 0x04}));
  EXPECT_EQ(Request({0x2B, 0x0E, 0x04, 0x00}), (Bytes{0xAB, 0x04}));
  EXPECT_EQ(Request({0x2B, 0x0E, 0x01, 0x01}), DeviceIdResponse(1, 0x81, 0x00, 0, {{1, ""}, {2, "r"}}));
}

TEST_F(CoreServer, DeviceIdentificationOfOneObject) {
  model.identity = {{0, "Acme"}, {1, "X1"}, {2, "1.0"}, {5, "M5"}, {0xA0, "own"}};
  EXPECT_EQ(Request({0x2B, 0x0E, 0x04, 0x00}), DeviceIdResponse(4, 0x83, 0, 0, {{0, "Acme"}}));
  EXPECT_EQ(Request({0x2B, 0x0E, 0x04, 0x05}), DeviceIdResponse(4, 0x83, 0, 0, {{5, "M5"}}));
  EXPECT_EQ(Request({0x2B, 0x0E, 0x04, 0xA0}), DeviceIdResponse(4, 0x83, 0, 0, {{0xA0, "own"}}));
  // Asked for by itself, an object the device does not have is an error
  EXPECT_EQ(Request({0x2B, 0x0E, 0x04, 0x03}), (Bytes{0xAB, 0x02}));
  EXPECT_EQ(Request({0x2B, 0x0E, 0x04, 0x40}), (Bytes{0xAB, 0x02}));
  EXPECT_EQ(Request({0x2B, 0x0E, 0x04, 0xFF}), (Bytes{0xAB, 0x02}));
}

TEST_F(CoreServer, DeviceIdentificationRefusals) {
  // A model without an identification
  EXPECT_EQ(Request({0x2B, 0x0E, 0x01, 0x00}), (Bytes{0xAB, 0x01}));
  EXPECT_EQ(Request({0x2B, 0x0E, 0x04, 0x00}), (Bytes{0xAB, 0x01}));
  EXPECT_EQ(Request({0x2B, 0x0E, 0x01, 0x40}), (Bytes{0xAB, 0x01}));

  model.identity = {{0, "Acme"}, {1, "X1"}, {2, "1.0"}};
  // Codes there are none of, and requests of the wrong length
  EXPECT_EQ(Request({0x2B, 0x0E, 0x00, 0x00}), (Bytes{0xAB, 0x03}));
  EXPECT_EQ(Request({0x2B, 0x0E, 0x05, 0x00}), (Bytes{0xAB, 0x03}));
  EXPECT_EQ(Request({0x2B, 0x0E, 0xFF, 0x00}), (Bytes{0xAB, 0x03}));
  EXPECT_EQ(Request({0x2B, 0x0E, 0x01}), (Bytes{0xAB, 0x03}));
  EXPECT_EQ(Request({0x2B, 0x0E}), (Bytes{0xAB, 0x03}));
  EXPECT_EQ(Request({0x2B, 0x0E, 0x01, 0x00, 0x00}), (Bytes{0xAB, 0x03}));

  // What the model reports for an object is passed on, wherever in the request it comes up
  model.identity_failure[1] = ExceptionCode::kServerDeviceBusy;
  EXPECT_EQ(Request({0x2B, 0x0E, 0x01, 0x00}), (Bytes{0xAB, 0x06}));
  EXPECT_EQ(Request({0x2B, 0x0E, 0x04, 0x01}), (Bytes{0xAB, 0x06}));
  EXPECT_EQ(Request({0x2B, 0x0E, 0x04, 0x00}), DeviceIdResponse(4, 0x81, 0, 0, {{0, "Acme"}}));
  model.identity_failure.clear();
  model.identity_failure[0x85] = ExceptionCode::kServerDeviceFailure;  // found while working out the level
  EXPECT_EQ(Request({0x2B, 0x0E, 0x01, 0x00}), (Bytes{0xAB, 0x04}));
  model.identity_failure.clear();
  model.identity_failure[5] = ExceptionCode::kServerDeviceFailure;
  EXPECT_EQ(Request({0x2B, 0x0E, 0x01, 0x00}), (Bytes{0xAB, 0x04}));
}

TEST_F(CoreServer, OtherEncapsulatedProtocolsGoToTheModel) {
  model.identity = {{0, "Acme"}, {1, "X1"}, {2, "1.0"}};
  // MEI type 13 is CANopen: not the library's business, so the model gets it like any unknown function code
  EXPECT_EQ(Request({0x2B, 0x0D, 0x01, 0x02}), (Bytes{0x2B, 0x02, 0x01, 0x0D}));
  EXPECT_EQ(Request({0x2B}), (Bytes{0x2B}));
}

TEST(CorePdu, KnowsWhereADeviceIdentificationEnds) {
  const auto length = [](Direction direction, const Bytes &pdu) {
    return DeterminePduLength(direction, pdu, ByteOrder::BigEndian);
  };
  // Requests are four bytes; other encapsulated protocols are not known
  EXPECT_EQ(length(Direction::kRequest, {0x2B}).kind, PduLength::kNeedMore);
  EXPECT_EQ(length(Direction::kRequest, {0x2B}).size, 2U);
  EXPECT_EQ(length(Direction::kRequest, {0x2B, 0x0E}).kind, PduLength::kKnown);
  EXPECT_EQ(length(Direction::kRequest, {0x2B, 0x0E}).size, 4U);
  EXPECT_EQ(length(Direction::kRequest, {0x2B, 0x0D}).kind, PduLength::kUnknown);
  EXPECT_EQ(length(Direction::kResponse, {0x2B, 0x0D, 0x00}).kind, PduLength::kUnknown);
  EXPECT_EQ(length(Direction::kResponse, {0xAB, 0x01}).size, 2U);

  // A response is as long as its objects say, which shows only as they arrive
  const Bytes response = DeviceIdResponse(1, 0x81, 0, 0, {{0, "Acme"}, {1, ""}, {2, "1.0"}});
  for (size_t size = 1; size < response.size(); ++size) {
    const PduLength partial = length(Direction::kResponse, Bytes(response.begin(), response.begin() + size));
    if (partial.kind == PduLength::kKnown) {
      EXPECT_EQ(partial.size, response.size());  // once the last object's length has arrived
      EXPECT_GE(size, response.size() - 3);
    } else {
      ASSERT_EQ(partial.kind, PduLength::kNeedMore) << size;
      EXPECT_GT(partial.size, size);
      EXPECT_LE(partial.size, response.size());
    }
  }
  EXPECT_EQ(length(Direction::kResponse, response).kind, PduLength::kKnown);
  EXPECT_EQ(length(Direction::kResponse, response).size, response.size());
  EXPECT_EQ(length(Direction::kResponse, DeviceIdResponse(1, 0x81, 0, 0, {})).size, 7U);

  // Objects that add up to more than a PDU can hold are not Modbus
  const Bytes too_long = DeviceIdResponse(1, 0x81, 0, 0, {{0, std::string(200, 'a')}, {1, std::string(200, 'b')}});
  EXPECT_EQ(length(Direction::kResponse, Bytes(too_long.begin(), too_long.begin() + 220)).kind, PduLength::kInvalid);
}

TEST_F(CoreServer, OverfullFifoIsAnError) {
  model.fifo.assign(32, 1);
  EXPECT_EQ(Request({0x18, 0x00, 0x00}).size(), 2U);
}

TEST_F(CoreServer, RandomRequestsStayInBounds) {
  std::mt19937 random(3);
  model.file.resize(50);
  model.fifo = {1, 2, 3};
  model.identity = {{0, std::string(200, 'v')}, {1, "p"}, {2, std::string(244, 'r')}, {5, std::string(90, 'm')}};
  for (unsigned id = 0x80; id <= 0xFF; id += 3) {
    model.identity[static_cast<uint8_t>(id)] = std::string(id % 50, 'o');
  }
  // Guard bytes behind the buffer show writes past the PDU limit
  Bytes response(kMaxPduSize + 16, 0xA5);
  for (int i = 0; i < 200000; ++i) {
    Bytes request(1 + random() % (i % 8 == 0 ? kMaxPduSize : 24));
    std::generate(request.begin(), request.end(),
                  [&] { return static_cast<uint8_t>(random() % 3 == 0 ? random() : random() % 8); });
    request[0] = static_cast<uint8_t>(1 + random() % 25);
    if (i % 16 == 3 && request.size() >= 4) {
      // Device identification, with objects that fill several responses
      request = {0x2B, 0x0E, static_cast<uint8_t>(random() % 6), static_cast<uint8_t>(random())};
    }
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

namespace {

/** @brief A model that refuses every register write with one code, and reports sizes beyond what it was given. */
class OddModel final : public DataModel {
 public:
  ExceptionCode WriteHoldingRegisters(uint16_t /*address*/, RegisterView /*in*/) override { return refusal; }
  ExceptionCode ReportServerId(ByteSpan out, size_t &size) override { return Claim(out, size); }
  ExceptionCode Diagnostics(uint16_t /*sub_function*/, ByteView /*data*/, ByteSpan out, size_t &size) override {
    return Claim(out, size);
  }
  ExceptionCode HandleCustom(uint8_t /*function_code*/, ByteView /*request*/, ByteSpan out, size_t &size) override {
    return Claim(out, size);
  }

  ExceptionCode refusal = ExceptionCode::kNone;
  size_t beyond = 0;  // how many bytes more than there is room for

 private:
  ExceptionCode Claim(ByteSpan out, size_t &size) const {
    size = out.size() + beyond;
    return ExceptionCode::kNone;
  }
};

}  // namespace

TEST(CoreServerLimits, NeedsARequestAndRoomForAnyResponse) {
  ArrayModel model;
  Server server;
  Bytes response(kMaxPduSize);
  EXPECT_EQ(server.ProcessPdu(model, ByteView(), response), 0U);
  EXPECT_EQ(server.ProcessPdu(model, Bytes{0x03, 0, 0, 0, 1}, ByteSpan(response.data(), kMaxPduSize - 1)), 0U);
  // Neither was a message: the event log starts with the request that reads it
  response.resize(server.ProcessPdu(model, Bytes{0x0C}, response));
  EXPECT_EQ(response, (Bytes{0x0C, 0x07, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x80}));

  // The same through a session: with too little room for a reply, nothing is answered
  uint8_t small[16];
  size_t reply_size = 99;
  const Bytes pdu{0x03, 0, 0, 0, 1};
  EXPECT_EQ(ServeAdu<RtuFraming>(server, model, 1, Adu(1, 0, ByteView(pdu.data(), pdu.size())), small, reply_size),
            ServeResult::kIgnored);
  EXPECT_EQ(reply_size, 0U);
}

TEST(CoreServerLimits, AModelThatReportsMoreThanItHadRoomForIsAServerFailure) {
  OddModel model;
  Server server;
  const auto request = [&](const Bytes &pdu) {
    Bytes response(kMaxPduSize);
    response.resize(server.ProcessPdu(model, pdu, response));
    return response;
  };
  // Filling the room to the last byte is fine
  EXPECT_EQ(request({0x11}).size(), kMaxPduSize);
  EXPECT_EQ(request({0x08, 0x00, 0x02, 0x00, 0x00}).size(), kMaxPduSize);
  EXPECT_EQ(request({0x41, 0x01}).size(), kMaxPduSize);
  model.beyond = 1;
  EXPECT_EQ(request({0x11}), (Bytes{0x91, 0x04}));
  EXPECT_EQ(request({0x08, 0x00, 0x02, 0x00, 0x00}), (Bytes{0x88, 0x04}));
  EXPECT_EQ(request({0x41, 0x01}), (Bytes{0xC1, 0x04}));
  // Diagnostics needs its sub-function, with or without a model that knows it
  EXPECT_EQ(request({0x08, 0x00}), (Bytes{0x88, 0x03}));
}

TEST(CoreServerLimits, TheEventLogRecordsHowEachRequestEnded) {
  // Send events as the specification defines them: bit 6, and bit 0 for exceptions 1 to 3, bit 1 for 4, bit 2 for
  // 5 and 6. The other codes have no bit of their own.
  const std::vector<std::pair<ExceptionCode, uint8_t>> cases = {
      {ExceptionCode::kIllegalFunction, 0x41},
      {ExceptionCode::kIllegalDataAddress, 0x41},
      {ExceptionCode::kIllegalDataValue, 0x41},
      {ExceptionCode::kServerDeviceFailure, 0x42},
      {ExceptionCode::kAcknowledge, 0x44},
      {ExceptionCode::kServerDeviceBusy, 0x44},
      {ExceptionCode::kMemoryParityError, 0x40},
      {ExceptionCode::kGatewayPathUnavailable, 0x40},
      {ExceptionCode::kGatewayTargetDeviceFailedToRespond, 0x40},
  };
  for (const auto &entry : cases) {
    OddModel model;
    model.refusal = entry.first;
    Server server;
    Bytes response(kMaxPduSize);
    response.resize(server.ProcessPdu(model, Bytes{0x06, 0x00, 0x00, 0x00, 0x01}, response));
    EXPECT_EQ(response, (Bytes{0x86, static_cast<uint8_t>(entry.first)}));
    response.resize(kMaxPduSize);
    response.resize(server.ProcessPdu(model, Bytes{0x0C}, response));
    // No event is counted for an exception; two messages; newest first: this request, the answer, the write
    EXPECT_EQ(response, (Bytes{0x0C, 0x09, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0x80, entry.second, 0x80}))
        << static_cast<int>(entry.first);
  }
  OddModel model;
  Server server;
  Bytes response(kMaxPduSize);
  response.resize(server.ProcessPdu(model, Bytes{0x06, 0x00, 0x00, 0x00, 0x01}, response));
  EXPECT_EQ(response, (Bytes{0x06, 0x00, 0x00, 0x00, 0x01}));
  response.resize(kMaxPduSize);
  response.resize(server.ProcessPdu(model, Bytes{0x0C}, response));
  EXPECT_EQ(response, (Bytes{0x0C, 0x09, 0x00, 0x00, 0x00, 0x01, 0x00, 0x02, 0x80, 0x40, 0x80}));
}

TEST_F(CoreServer, AFileReadHasToFitItsResponse) {
  model.file.assign(200, 0x4242);
  // 121 registers are answered with 244 of the 245 bytes a response may carry
  const Bytes response = Request({0x14, 0x07, 0x06, 0x00, 0x04, 0x00, 0x00, 0x00, 121});
  ASSERT_EQ(response.size(), 246U);
  EXPECT_EQ(response[1], 244);
  EXPECT_EQ(response[2], 243);
  EXPECT_EQ(response[3], 0x06);
  EXPECT_EQ(response[245], 0x42);
  // One more register in a second group would make it 248
  EXPECT_EQ(Request({0x14, 0x0E, 0x06, 0x00, 0x04, 0x00, 0x00, 0x00, 121, 0x06, 0x00, 0x04, 0x00, 0x00, 0x00, 0x01}),
            (Bytes{0x94, 0x03}));
  EXPECT_EQ(Request({0x14, 0x07, 0x06, 0x00, 0x04, 0x00, 0x00, 0x00, 126}), (Bytes{0x94, 0x03}));
  EXPECT_EQ(Request({0x14, 0x07, 0x07, 0x00, 0x04, 0x00, 0x00, 0x00, 0x01}), (Bytes{0x94, 0x03})) << "reference type";
  EXPECT_EQ(Request({0x14, 0x08, 0x06, 0x00, 0x04, 0x00, 0x00, 0x00, 0x01, 0x00}), (Bytes{0x94, 0x03})) << "byte count";
  EXPECT_EQ(Request({0x14, 0x07, 0x06, 0x00, 0x04, 0x00, 0x00, 0x00}), (Bytes{0x94, 0x03})) << "cut short";
  // What the model refuses is passed on
  EXPECT_EQ(Request({0x14, 0x07, 0x06, 0x00, 0x04, 0x00, 199, 0x00, 0x02}), (Bytes{0x94, 0x02}));
}

TEST_F(CoreServer, AFileWriteThatTheModelRefusesIsAnException) {
  model.file.resize(10);
  EXPECT_EQ(Request({0x15, 0x0B, 0x06, 0x00, 0x04, 0x00, 0x09, 0x00, 0x02, 0x11, 0x11, 0x22, 0x22}),
            (Bytes{0x95, 0x02}));
  // A request whose layout is wrong is refused before the model sees any of it, also when its first record is fine
  model.writes = 0;
  EXPECT_EQ(Request({0x15, 0x12, 0x06, 0x00, 0x04, 0x00, 0x01, 0x00, 0x01, 0x11, 0x11,  //
                     0x07, 0x00, 0x04, 0x00, 0x02, 0x00, 0x01, 0x22, 0x22}),
            (Bytes{0x95, 0x03}));
  EXPECT_EQ(model.writes, 0);
  EXPECT_EQ(model.file[1], 0);
}
