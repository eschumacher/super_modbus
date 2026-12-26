#include <algorithm>
#include <cstdint>
#include <gtest/gtest.h>
#include <random>
#include <string>
#include <vector>
#include "../support/padded.hpp"
#include "super_modbus/core/core.hpp"

using namespace supermb;        // NOLINT(google-build-using-namespace)
using namespace supermb::core;  // NOLINT(google-build-using-namespace)

namespace {

using Bytes = std::vector<uint8_t>;

struct Message {
  uint8_t unit_id;
  uint16_t transaction_id;
  Bytes pdu;

  bool operator==(const Message &other) const {
    return unit_id == other.unit_id && transaction_id == other.transaction_id && pdu == other.pdu;
  }
};

void PrintTo(const Message &message, std::ostream *os) {
  *os << "unit " << int{message.unit_id} << " tid " << message.transaction_id << " "
      << ::testing::PrintToString(message.pdu);
}

template <typename Framing>
Bytes Encode(const Message &message) {
  Bytes out(Framing::kMaxAduSize);
  out.resize(Framing::Encode(Adu(message.unit_id, message.transaction_id, message.pdu), out));
  return out;
}

template <typename Decoder>
Message ToMessage(const Decoder &decoder) {
  const Adu adu = decoder.Frame();
  return {adu.unit_id, adu.transaction_id, {adu.pdu.begin(), adu.pdu.end()}};
}

/** @brief Feed `stream` in chunks of `chunk_size` (0 = random sizes) and collect every frame. */
template <typename Framing>
std::vector<Message> DecodeAll(Direction direction, const Bytes &stream, size_t chunk_size) {
  std::mt19937 random(1);
  typename Framing::Decoder decoder(direction);
  std::vector<Message> messages;
  for (size_t offset = 0; offset < stream.size();) {
    const size_t wanted = chunk_size != 0 ? chunk_size : 1 + random() % 40;
    ByteView in = ByteView(stream).Skip(offset).First(wanted);
    offset += in.size();
    while (decoder.Next(in)) {
      messages.push_back(ToMessage(decoder));
    }
  }
  return messages;
}

const std::vector<Bytes> &RequestPdus() {
  static const std::vector<Bytes> pdus = [] {
    std::vector<Bytes> list{
        {0x01, 0x00, 0x13, 0x00, 0x13},
        {0x03, 0x00, 0x6B, 0x00, 0x03},
        {0x05, 0x00, 0xAC, 0xFF, 0x00},
        {0x07},
        {0x08, 0x00, 0x00, 0xA5, 0x37},
        {0x0B},
        {0x0C},
        {0x0F, 0x00, 0x13, 0x00, 0x0A, 0x02, 0xCD, 0x01},
        {0x10, 0x00, 0x01, 0x00, 0x02, 0x04, 0x00, 0x0A, 0x01, 0x02},
        {0x11},
        {0x14, 0x07, 0x06, 0x00, 0x04, 0x00, 0x01, 0x00, 0x02},
        {0x15, 0x09, 0x06, 0x00, 0x04, 0x00, 0x07, 0x00, 0x01, 0x06, 0xAF},
        {0x16, 0x00, 0x04, 0x00, 0xF2, 0x00, 0x25},
        {0x17, 0x00, 0x03, 0x00, 0x06, 0x00, 0x0E, 0x00, 0x01, 0x02, 0x00, 0xFF},
        {0x18, 0x04, 0xDE},
        {0x41, 0x01, 0x02, 0x03},  // user-defined: length unknown to the library
        {0x2B, 0x0E, 0x01, 0x00},  // Read Device Identification
        {0x2B, 0x0D, 0x01, 0x02},  // another protocol in function code 43: likewise
    };
    list.push_back(supermb::test::Padded({0x10, 0x00, 0x00, 0x00, 0x7B, 0xF6}, 6 + 0xF6, 0x3A));  // the longest
    return list;
  }();
  return pdus;
}

const std::vector<Bytes> &ResponsePdus() {
  static const std::vector<Bytes> pdus{
      {0x01, 0x03, 0xCD, 0x6B, 0x05},
      {0x03, 0x06, 0x02, 0x2B, 0x00, 0x00, 0x00, 0x64},
      {0x06, 0x00, 0x01, 0x00, 0x03},
      {0x07, 0x6D},
      {0x08, 0x00, 0x00, 0xA5, 0x37},
      {0x0B, 0xFF, 0xFF, 0x01, 0x08},
      {0x0C, 0x08, 0x00, 0x00, 0x01, 0x08, 0x01, 0x21, 0x20, 0x00},
      {0x10, 0x00, 0x01, 0x00, 0x02},
      {0x11, 0x02, 0x01, 0xFF},
      {0x14, 0x06, 0x05, 0x06, 0x0D, 0xFE, 0x00, 0x20},
      {0x16, 0x00, 0x04, 0x00, 0xF2, 0x00, 0x25},
      {0x17, 0x02, 0x00, 0xFE},
      {0x18, 0x00, 0x06, 0x00, 0x02, 0x01, 0xB8, 0x12, 0x84},
      {0x83, 0x02},
      {0xC1, 0x01},
      {0x41, 0x09, 0x08},
  };
  return pdus;
}

template <typename Framing>
class CoreFraming : public ::testing::Test {
 protected:
  static std::vector<Message> Messages(const std::vector<Bytes> &pdus) {
    std::vector<Message> messages;
    uint16_t id = 1;
    for (const Bytes &pdu : pdus) {
      messages.push_back(
          {static_cast<uint8_t>(id), static_cast<uint16_t>(Framing::kHasTransactionId ? id * 300 : 0), pdu});
      ++id;
    }
    return messages;
  }

  static void ExpectRoundTrip(Direction direction, const std::vector<Bytes> &pdus) {
    const std::vector<Message> messages = Messages(pdus);
    Bytes stream;
    for (const Message &message : messages) {
      const Bytes frame = Encode<Framing>(message);
      ASSERT_FALSE(frame.empty());
      stream.insert(stream.end(), frame.begin(), frame.end());
    }
    for (size_t chunk_size : {size_t{1}, size_t{2}, size_t{7}, size_t{8}, size_t{64}, stream.size(), size_t{0}}) {
      SCOPED_TRACE(chunk_size);
      EXPECT_EQ(DecodeAll<Framing>(direction, stream, chunk_size), messages);
    }
  }
};

using Framings = ::testing::Types<RtuFraming, AsciiFraming, MbapFraming>;
TYPED_TEST_SUITE(CoreFraming, Framings);

}  // namespace

TYPED_TEST(CoreFraming, RequestsSurviveAnySplit) {
  TestFixture::ExpectRoundTrip(Direction::kRequest, RequestPdus());
}

TYPED_TEST(CoreFraming, ResponsesSurviveAnySplit) {
  TestFixture::ExpectRoundTrip(Direction::kResponse, ResponsePdus());
}

TYPED_TEST(CoreFraming, BytesWantedNeverReachesIntoTheNextFrame) {
  for (const Message &message : TestFixture::Messages(RequestPdus())) {
    const Bytes frame = Encode<TypeParam>(message);
    typename TypeParam::Decoder decoder(Direction::kRequest);
    size_t offset = 0;
    bool done = false;
    while (!done) {
      const size_t wanted = decoder.BytesWanted();
      ASSERT_GT(wanted, 0U);
      ASSERT_LE(offset + wanted, frame.size());
      ByteView in(&frame[offset], wanted);
      offset += wanted;
      done = decoder.Next(in);
    }
    EXPECT_EQ(offset, frame.size());
    EXPECT_EQ(ToMessage(decoder), message);
  }
}

TYPED_TEST(CoreFraming, EncodeWorksInPlace) {
  const Bytes pdu{0x03, 0x02, 0x12, 0x34};
  const Bytes expected = Encode<TypeParam>({9, 7, pdu});
  Bytes buffer(TypeParam::kMaxAduSize);
  std::copy(pdu.begin(), pdu.end(), buffer.begin() + TypeParam::kPduOffset);
  buffer.resize(TypeParam::Encode(Adu(9, 7, ByteView(&buffer[TypeParam::kPduOffset], pdu.size())), buffer));
  EXPECT_EQ(buffer, expected);
}

TYPED_TEST(CoreFraming, EncodeRejectsWhatDoesNotFit) {
  Bytes out(TypeParam::kMaxAduSize);
  EXPECT_EQ(TypeParam::Encode(Adu(1, 0, ByteView()), out), 0U);
  EXPECT_EQ(TypeParam::Encode(Adu(1, 0, Bytes(kMaxPduSize + 1)), out), 0U);
  EXPECT_EQ(TypeParam::Encode(Adu(1, 0, Bytes(kMaxPduSize)), out), TypeParam::kMaxAduSize);
  EXPECT_EQ(TypeParam::Encode(Adu(1, 0, Bytes(kMaxPduSize)), ByteSpan(out).First(out.size() - 1)), 0U);
}

TYPED_TEST(CoreFraming, RandomInputIsHarmless) {
  std::mt19937 random(7);
  for (int round = 0; round < 200; ++round) {
    typename TypeParam::Decoder decoder(round % 2 == 0 ? Direction::kRequest : Direction::kResponse);
    for (int chunk = 0; chunk < 20 && !decoder.Failed(); ++chunk) {
      Bytes noise(random() % 300);
      std::generate(noise.begin(), noise.end(), [&] { return static_cast<uint8_t>(random()); });
      ByteView in(noise);
      while (decoder.Next(in)) {
        EXPECT_LE(decoder.Frame().pdu.size(), kMaxPduSize);
        EXPECT_GE(decoder.Frame().pdu.size(), 1U);
      }
    }
  }
}

TEST(CoreRtuFraming, MatchesReferenceFrame) {
  EXPECT_EQ(Encode<RtuFraming>({0x11, 0, {0x03, 0x00, 0x6B, 0x00, 0x03}}),
            (Bytes{0x11, 0x03, 0x00, 0x6B, 0x00, 0x03, 0x76, 0x87}));
}

namespace {

/** @brief Kinds of line noise followed by a valid request. */
std::vector<Bytes> Noises(const Bytes &frame) {
  Bytes corrupt = frame;
  corrupt[3] ^= 0x10;
  return {
      {0x00},
      {0xFF, 0xFF, 0xFF},
      {0x01, 0x03},
      {0x07, 0x08, 0x09},                          // resembles a function code of unknown length
      {0x01, 0x10, 0x00, 0x00, 0x00, 0x7B, 0xF6},  // resembles a write with 246 more bytes to come
      corrupt,
      {frame.begin(), frame.begin() + 5},
  };
}

}  // namespace

TEST(CoreRtuFraming, IdleLineReleasesFramesBehindNoise) {
  const Message message{0x11, 0, {0x03, 0x00, 0x6B, 0x00, 0x03}};
  const Bytes frame = Encode<RtuFraming>(message);
  for (const Bytes &noise : Noises(frame)) {
    SCOPED_TRACE(::testing::PrintToString(noise));
    Bytes stream = noise;
    for (int i = 0; i < 3; ++i) {
      stream.insert(stream.end(), frame.begin(), frame.end());
    }
    RtuFraming::Decoder decoder(Direction::kRequest);
    std::vector<Message> messages;
    ByteView in(stream);
    while (decoder.Next(in)) {
      messages.push_back(ToMessage(decoder));
    }
    while (decoder.NotifyIdle()) {
      messages.push_back(ToMessage(decoder));
    }
    EXPECT_EQ(messages, std::vector<Message>(3, message));
  }
}

TEST(CoreRtuFraming, WithoutIdleSignalNoiseOnlyDelaysWhatFollows) {
  const Message message{0x11, 0, {0x03, 0x00, 0x6B, 0x00, 0x03}};
  const Bytes frame = Encode<RtuFraming>(message);
  for (const Bytes &noise : Noises(frame)) {
    SCOPED_TRACE(::testing::PrintToString(noise));
    Bytes stream = noise;
    for (int i = 0; i < 40; ++i) {
      stream.insert(stream.end(), frame.begin(), frame.end());
    }
    for (size_t chunk_size : {size_t{1}, size_t{8}, stream.size()}) {
      EXPECT_EQ(DecodeAll<RtuFraming>(Direction::kRequest, stream, chunk_size), std::vector<Message>(40, message));
    }
  }
}

TEST(CoreAsciiFraming, MatchesReferenceFrame) {
  const Bytes frame = Encode<AsciiFraming>({0x11, 0, {0x03, 0x00, 0x6B, 0x00, 0x03}});
  EXPECT_EQ(std::string(frame.begin(), frame.end()), ":1103006B00037E\r\n");
}

TEST(CoreAsciiFraming, SkipsInvalidFrames) {
  const std::string valid = ":1103006B00037E\r\n";
  // The second is a correct frame but for its missing colon
  for (const std::string noise :
       {"garbage", "1103006B00037E\r\n", ":1103006B00037F\r\n", ":1103", ":11G3006B00037E\r\n", ":1103006B0003E\r\n",
        ":\r\n", ":1103006B00037E\r\r", ":1103006B00037E\n"}) {
    const std::string text = noise + valid;
    EXPECT_EQ(DecodeAll<AsciiFraming>(Direction::kRequest, Bytes(text.begin(), text.end()), 1),
              (std::vector<Message>{{0x11, 0, {0x03, 0x00, 0x6B, 0x00, 0x03}}}))
        << noise;
  }
}

TEST(CoreAsciiFraming, AcceptsLowerCase) {
  const std::string text = ":1103006b00037e\r\n";
  EXPECT_EQ(DecodeAll<AsciiFraming>(Direction::kRequest, Bytes(text.begin(), text.end()), 1),
            (std::vector<Message>{{0x11, 0, {0x03, 0x00, 0x6B, 0x00, 0x03}}}));
}

TEST(CoreAsciiFraming, WritesEveryDigitInUpperCaseAndReadsBothCases) {
  const Message message{0x01, 0, {0x23, 0x45, 0x67, 0x89, 0xAB, 0xCD, 0xEF}};
  const std::string upper = ":0123456789ABCDEF40\r\n";
  EXPECT_EQ(Encode<AsciiFraming>(message), Bytes(upper.begin(), upper.end()));
  const std::string lower = ":0123456789abcdef40\r\n";
  EXPECT_EQ(DecodeAll<AsciiFraming>(Direction::kRequest, Bytes(lower.begin(), lower.end()), 1),
            std::vector<Message>{message});
}

TEST(CoreMbapFraming, CarriesEveryTransactionId) {
  for (const uint16_t id : {0x0000, 0x0001, 0x7FFF, 0x8000, 0xFFFF}) {
    const Message message{1, id, {0x07}};
    EXPECT_EQ(DecodeAll<MbapFraming>(Direction::kRequest, Encode<MbapFraming>(message), 1),
              std::vector<Message>{message})
        << id;
  }
}

TEST(CoreMbapFraming, MatchesReferenceFrame) {
  EXPECT_EQ(Encode<MbapFraming>({0xFF, 0x1501, {0x04, 0x02, 0x00, 0x05}}),
            (Bytes{0x15, 0x01, 0x00, 0x00, 0x00, 0x05, 0xFF, 0x04, 0x02, 0x00, 0x05}));
}

TEST(CoreMbapFraming, FailsOnInvalidHeaderUntilReset) {
  for (const Bytes &header : {Bytes{0, 1, 0, 1, 0, 6, 1, 3},       // protocol id
                              Bytes{0, 1, 0, 0, 0, 0, 1, 7},       // length 0
                              Bytes{0, 1, 0, 0, 0, 1, 1, 3},       // no function code
                              Bytes{0, 1, 0, 0, 0, 255, 1, 3}}) {  // longer than any PDU
    MbapFraming::Decoder decoder(Direction::kRequest);
    ByteView in(header);
    EXPECT_FALSE(decoder.Next(in));
    EXPECT_TRUE(decoder.Failed());
    EXPECT_EQ(decoder.BytesWanted(), 0U);

    decoder.Reset();
    const Bytes frame = Encode<MbapFraming>({1, 2, {0x07}});
    in = ByteView(frame);
    EXPECT_TRUE(decoder.Next(in));
  }
}

TEST(CoreAsciiFraming, AFrameThatIsTooLongIsDroppedAndTheNextOneRead) {
  // The longest frame there can be: unit id, 253 bytes of PDU, checksum
  Message longest{0x11, 0, Bytes(kMaxPduSize, 0x5A)};
  longest.pdu[0] = 0x41;
  const Bytes frame = Encode<AsciiFraming>(longest);
  ASSERT_EQ(frame.size(), AsciiFraming::kMaxAduSize);
  EXPECT_EQ(DecodeAll<AsciiFraming>(Direction::kRequest, frame, 7), (std::vector<Message>{longest}));

  // One more byte than that cannot be a frame, whatever it ends with
  const std::string valid = ":1103006B00037E\r\n";
  for (const size_t digits : {512U, 514U, 2000U}) {
    const std::string text = ":" + std::string(digits, '1') + "\r\n" + valid;
    EXPECT_EQ(DecodeAll<AsciiFraming>(Direction::kRequest, Bytes(text.begin(), text.end()), 5),
              (std::vector<Message>{{0x11, 0, {0x03, 0x00, 0x6B, 0x00, 0x03}}}))
        << digits;
  }
}
