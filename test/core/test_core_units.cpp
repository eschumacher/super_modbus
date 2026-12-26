#include <cstdint>
#include <gtest/gtest.h>
#include <vector>
#include "array_model.hpp"
#include "super_modbus/core/core.hpp"

// Several units behind one session, the request function, and replies that are given later

using namespace supermb;        // NOLINT(google-build-using-namespace)
using namespace supermb::core;  // NOLINT(google-build-using-namespace)

namespace {

using supermb::test::ArrayModel;
using Bytes = std::vector<uint8_t>;

/** @brief A session and what it sent in answer to one frame. */
template <typename Framing>
class Line {
 public:
  explicit Line(UnitMap &units)
      : session(units) {}
  Line(DataModel &model, uint8_t unit_id)
      : session(model, unit_id) {}

  /** @brief Send one request; returns the reply PDU, empty if nothing was answered. */
  Bytes Send(uint8_t unit_id, const Bytes &pdu, uint16_t transaction_id = 7) {
    Bytes frame(Framing::kMaxAduSize);
    frame.resize(Framing::Encode(Adu(unit_id, transaction_id, pdu), frame));
    ByteView in(frame);
    Bytes out(Framing::kMaxAduSize);
    out.resize(session.Process(in, out));
    return Decode(out, unit_id, transaction_id);
  }

  /** @brief The PDU of a frame the session encoded, which has to carry this unit and transaction id. */
  static Bytes Decode(const Bytes &frame, uint8_t unit_id, uint16_t transaction_id) {
    if (frame.empty()) {
      return {};
    }
    typename Framing::Decoder decoder(Direction::kResponse);
    ByteView in(frame);
    if (!decoder.Next(in) && !decoder.NotifyIdle()) {
      ADD_FAILURE() << "the session sent something that is not a frame";
      return {};
    }
    EXPECT_EQ(decoder.Frame().unit_id, unit_id);
    if (Framing::kHasTransactionId) {
      EXPECT_EQ(decoder.Frame().transaction_id, transaction_id);
    }
    return Bytes(decoder.Frame().pdu.begin(), decoder.Frame().pdu.end());
  }

  ServerSession<Framing> session;
};

const Bytes kReadRegister0{0x03, 0, 0, 0, 1};
const Bytes kWrite9ToRegister1{0x06, 0, 1, 0, 9};

struct Site {
  Site() {
    pump.holding[0] = 0x1111;
    tank.holding[0] = 0x2222;
    units.Add(1, pump);
    units.Add(2, tank);
  }
  ArrayModel pump;
  ArrayModel tank;
  UnitTable<3> units;
};

/** @brief A request function that does what it is told, and remembers what it was asked. */
struct Gate {
  static RequestDecision Ask(void *gate, const RequestInfo &request) {
    Gate &self = *static_cast<Gate *>(gate);
    self.asked.push_back(request);
    self.pdus.emplace_back(request.pdu.begin(), request.pdu.end());
    return self.decision;
  }
  /** @brief What the function answers from now on. */
  void Decide(RequestDecision next) { decision = next; }
  RequestDecision decision = RequestDecision::Execute();
  std::vector<RequestInfo> asked;  // their PDU views are gone when the function returns: see `pdus`
  std::vector<Bytes> pdus;
};

}  // namespace

TEST(CoreUnitTable, HoldsAsManyUnitsAsItHasRoomForEachUnderItsOwnId) {
  ArrayModel first;
  ArrayModel second;
  ArrayModel third;
  UnitTable<2> units;
  EXPECT_EQ(units.size(), 0U);
  EXPECT_EQ(units.At(0), nullptr);
  EXPECT_TRUE(units.Add(10, first));
  EXPECT_FALSE(units.Add(10, second)) << "the id is taken";
  EXPECT_TRUE(units.Add(20, second));
  EXPECT_FALSE(units.Add(30, third)) << "the table is full";
  EXPECT_EQ(units.size(), 2U);

  ASSERT_NE(units.Find(10), nullptr);
  ASSERT_NE(units.Find(20), nullptr);
  EXPECT_EQ(&units.Find(10)->Model(), &first);
  EXPECT_EQ(&units.Find(20)->Model(), &second);
  EXPECT_EQ(units.Find(30), nullptr);
  EXPECT_EQ(units.At(0), units.Find(10));
  EXPECT_EQ(units.At(1), units.Find(20));
  EXPECT_EQ(units.At(2), nullptr);

  EXPECT_FALSE(units.Remove(30));
  EXPECT_TRUE(units.Remove(10));
  EXPECT_EQ(units.size(), 1U);
  EXPECT_EQ(units.Find(10), nullptr);
  ASSERT_NE(units.At(0), nullptr);
  EXPECT_EQ(&units.At(0)->Model(), &second);
  EXPECT_EQ(units.At(1), nullptr);
  EXPECT_TRUE(units.Add(30, third)) << "there is room again";
}

TEST(CoreUnits, EachUnitOnASerialLineAnswersToItsOwnId) {
  Site site;
  Line<RtuFraming> line(site.units);
  EXPECT_EQ(line.Send(1, kReadRegister0), (Bytes{0x03, 2, 0x11, 0x11}));
  EXPECT_EQ(line.Send(2, kReadRegister0), (Bytes{0x03, 2, 0x22, 0x22}));
  EXPECT_EQ(line.Send(3, kReadRegister0), Bytes{}) << "nobody has that id";

  EXPECT_EQ(line.Send(2, kWrite9ToRegister1), kWrite9ToRegister1);
  EXPECT_EQ(site.tank.holding[1], 9);
  EXPECT_EQ(site.pump.holding[1], 0) << "the write was for the other unit";

  const ServerCounters counters = line.session.Counters();
  EXPECT_EQ(counters.requests, 3U);
  EXPECT_EQ(counters.replies, 3U);
  EXPECT_EQ(counters.ignored, 1U);
}

TEST(CoreUnits, ASerialBroadcastIsCarriedOutByEveryUnitAndAnsweredByNone) {
  Site site;
  Line<AsciiFraming> line(site.units);
  EXPECT_EQ(line.Send(0, kWrite9ToRegister1), Bytes{});
  EXPECT_EQ(site.pump.holding[1], 9);
  EXPECT_EQ(site.tank.holding[1], 9);
  EXPECT_EQ(line.Send(0, kReadRegister0), Bytes{}) << "a read cannot be broadcast";

  const ServerCounters counters = line.session.Counters();
  EXPECT_EQ(counters.requests, 1U);
  EXPECT_EQ(counters.broadcasts, 1U);
  EXPECT_EQ(counters.replies, 0U);
  EXPECT_EQ(counters.ignored, 1U);
}

TEST(CoreUnits, ASerialBroadcastWithNoUnitsIsIgnored) {
  UnitTable<1> nobody;
  Line<RtuFraming> line(nobody);
  EXPECT_EQ(line.Send(0, kWrite9ToRegister1), Bytes{});
  EXPECT_EQ(line.session.Counters().ignored, 1U);
  EXPECT_EQ(line.session.Counters().requests, 0U);
}

TEST(CoreUnits, OverTcpSeveralUnitsAnswerToTheirOwnIdsOnly) {
  Site site;
  Line<MbapFraming> line(site.units);
  EXPECT_EQ(line.Send(1, kReadRegister0), (Bytes{0x03, 2, 0x11, 0x11}));
  EXPECT_EQ(line.Send(2, kReadRegister0), (Bytes{0x03, 2, 0x22, 0x22}));
  // "The device at this address" is not one device here
  EXPECT_EQ(line.Send(0, kReadRegister0), Bytes{});
  EXPECT_EQ(line.Send(255, kReadRegister0), Bytes{});
  line.session.SetAcceptAnyUnitId(true);
  EXPECT_EQ(line.Send(9, kReadRegister0), Bytes{}) << "which of the two would answer for unit 9?";

  // Unless a unit was given that id
  ArrayModel gateway;
  gateway.holding[0] = 0x3333;
  ASSERT_TRUE(site.units.Add(255, gateway));
  EXPECT_EQ(line.Send(255, kReadRegister0), (Bytes{0x03, 2, 0x33, 0x33}));
}

TEST(CoreUnits, OverTcpASingleUnitInAMapAnswersLikeASessionWithOneDataModel) {
  ArrayModel model;
  model.holding[0] = 0x1234;
  UnitTable<4> units;
  ASSERT_TRUE(units.Add(5, model));
  Line<MbapFraming> with_map(units);
  Line<MbapFraming> with_model(model, 5);
  for (const uint8_t unit_id : {uint8_t{5}, uint8_t{0}, uint8_t{255}, uint8_t{6}}) {
    EXPECT_EQ(with_map.Send(unit_id, kReadRegister0), with_model.Send(unit_id, kReadRegister0))
        << "unit " << int{unit_id};
  }
  EXPECT_EQ(with_map.Send(6, kReadRegister0), Bytes{});
  with_map.session.SetAcceptAnyUnitId(true);
  with_model.session.SetAcceptAnyUnitId(true);
  EXPECT_EQ(with_map.Send(6, kReadRegister0), (Bytes{0x03, 2, 0x12, 0x34}));
  EXPECT_EQ(with_model.Send(6, kReadRegister0), (Bytes{0x03, 2, 0x12, 0x34}));
}

TEST(CoreUnits, EachUnitKeepsItsOwnCommunicationEventCounter) {
  Site site;
  Line<RtuFraming> line(site.units);
  for (int i = 0; i < 3; ++i) {
    (void)line.Send(1, kReadRegister0);
  }
  (void)line.Send(2, kReadRegister0);
  // Function code 11: the status word, then the number of requests carried out
  EXPECT_EQ(line.Send(1, {0x0B}), (Bytes{0x0B, 0, 0, 0, 3}));
  EXPECT_EQ(line.Send(2, {0x0B}), (Bytes{0x0B, 0, 0, 0, 1}));
}

TEST(CoreUnits, SessionsThatShareAMapShareWhatEachUnitCounted) {
  Site site;
  Line<MbapFraming> first(site.units);
  Line<MbapFraming> second(site.units);
  (void)first.Send(1, kReadRegister0);
  (void)second.Send(1, kReadRegister0);
  EXPECT_EQ(second.Send(1, {0x0B}), (Bytes{0x0B, 0, 0, 0, 2}));
}

TEST(CoreUnits, AUnitCanBeAddedAndRemovedWhileTheSessionRuns) {
  Site site;
  Line<RtuFraming> line(site.units);
  ArrayModel late;
  late.holding[0] = 0x3333;
  EXPECT_EQ(line.Send(3, kReadRegister0), Bytes{});
  ASSERT_TRUE(site.units.Add(3, late));
  EXPECT_EQ(line.Send(3, kReadRegister0), (Bytes{0x03, 2, 0x33, 0x33}));
  ASSERT_TRUE(site.units.Remove(1));
  EXPECT_EQ(line.Send(1, kReadRegister0), Bytes{});
  EXPECT_EQ(line.Send(2, kReadRegister0), (Bytes{0x03, 2, 0x22, 0x22}));
}

TEST(CoreUnits, ACopiedSessionWithOneDataModelStillAnswers) {
  ArrayModel model;
  model.holding[0] = 0x1234;
  Line<RtuFraming> original(model, 1);
  Line<RtuFraming> copy = original;  // NOLINT(performance-unnecessary-copy-initialization): the copy is the test
  EXPECT_EQ(copy.Send(1, kReadRegister0), (Bytes{0x03, 2, 0x12, 0x34}));
  EXPECT_EQ(original.Send(1, kReadRegister0), (Bytes{0x03, 2, 0x12, 0x34}));
}

TEST(CoreRequestFunction, IsToldWhoIsAskedForWhat) {
  Site site;
  Line<MbapFraming> line(site.units);
  Gate gate;
  line.session.SetOnRequest(&Gate::Ask, &gate);

  EXPECT_EQ(line.Send(2, kReadRegister0, 0x0102), (Bytes{0x03, 2, 0x22, 0x22}));
  EXPECT_EQ(line.Send(9, kWrite9ToRegister1, 0x0304), Bytes{});
  ASSERT_EQ(gate.asked.size(), 2U);

  EXPECT_EQ(gate.asked[0].unit_id, 2);
  EXPECT_EQ(gate.asked[0].transaction_id, 0x0102);
  EXPECT_EQ(gate.asked[0].function_code, 0x03);
  EXPECT_EQ(gate.pdus[0], kReadRegister0);
  EXPECT_FALSE(gate.asked[0].broadcast);
  EXPECT_TRUE(gate.asked[0].known);

  EXPECT_EQ(gate.asked[1].unit_id, 9);
  EXPECT_EQ(gate.asked[1].transaction_id, 0x0304);
  EXPECT_EQ(gate.pdus[1], kWrite9ToRegister1);
  EXPECT_FALSE(gate.asked[1].known) << "no unit here has id 9";

  line.session.SetOnRequest(nullptr);
  EXPECT_EQ(line.Send(1, kReadRegister0), (Bytes{0x03, 2, 0x11, 0x11}));
  EXPECT_EQ(gate.asked.size(), 2U) << "it was taken away";
}

TEST(CoreRequestFunction, IsToldOfBroadcastsAndWhetherTheyWillBeCarriedOut) {
  Site site;
  Line<RtuFraming> line(site.units);
  Gate gate;
  line.session.SetOnRequest(&Gate::Ask, &gate);
  (void)line.Send(0, kWrite9ToRegister1);
  (void)line.Send(0, kReadRegister0);
  ASSERT_EQ(gate.asked.size(), 2U);
  EXPECT_TRUE(gate.asked[0].broadcast);
  EXPECT_TRUE(gate.asked[0].known);
  EXPECT_TRUE(gate.asked[1].broadcast);
  EXPECT_FALSE(gate.asked[1].known) << "a read cannot be broadcast";
  EXPECT_EQ(gate.asked[0].transaction_id, 0) << "serial lines have none";
}

TEST(CoreRequestFunction, CanRefuseARequestWithAnExceptionOfItsChoice) {
  Site site;
  Line<RtuFraming> line(site.units);
  Gate gate;
  line.session.SetOnRequest(&Gate::Ask, &gate);
  gate.Decide(RequestDecision::Refuse(ExceptionCode::kIllegalFunction));
  EXPECT_EQ(line.Send(1, kWrite9ToRegister1), (Bytes{0x86, 0x01}));
  EXPECT_EQ(site.pump.holding[1], 0) << "the unit never saw it";
  EXPECT_EQ(site.pump.writes, 0);

  // Also for a unit that is not here, as a gateway reports a path it does not have
  gate.Decide(RequestDecision::Refuse(ExceptionCode::kGatewayPathUnavailable));
  EXPECT_EQ(line.Send(9, kReadRegister0), (Bytes{0x83, 0x0A}));

  // A broadcast is refused in silence
  EXPECT_EQ(line.Send(0, kWrite9ToRegister1), Bytes{});
  EXPECT_EQ(site.pump.holding[1], 0);
  EXPECT_EQ(site.tank.holding[1], 0);

  const ServerCounters counters = line.session.Counters();
  EXPECT_EQ(counters.requests, 3U);
  EXPECT_EQ(counters.exceptions, 3U);
  EXPECT_EQ(counters.replies, 2U);
  EXPECT_EQ(counters.broadcasts, 1U);

  // "No exception" is no refusal
  gate.Decide(RequestDecision::Refuse(ExceptionCode::kNone));
  EXPECT_EQ(line.Send(1, kWrite9ToRegister1), kWrite9ToRegister1);
  EXPECT_EQ(site.pump.holding[1], 9);
}

TEST(CoreRequestFunction, CanHaveARequestIgnored) {
  Site site;
  Line<MbapFraming> line(site.units);
  Gate gate;
  line.session.SetOnRequest(&Gate::Ask, &gate);
  gate.Decide(RequestDecision::Ignore());
  EXPECT_EQ(line.Send(1, kWrite9ToRegister1), Bytes{});
  EXPECT_EQ(site.pump.writes, 0);
  EXPECT_EQ(line.session.Counters().ignored, 1U);
  EXPECT_EQ(line.session.Counters().requests, 0U);
}

TEST(CoreLateReplies, ARequestThatIsPutOffIsAnsweredWhenItsReplyIsGiven) {
  Site site;
  Line<MbapFraming> line(site.units);
  Gate gate;
  line.session.SetOnRequest(&Gate::Ask, &gate);
  gate.Decide(RequestDecision::Later());

  EXPECT_EQ(line.Send(40, kReadRegister0, 0x1001), Bytes{}) << "nothing is sent now";
  EXPECT_EQ(line.Send(41, kWrite9ToRegister1, 0x1002), Bytes{});
  ASSERT_EQ(gate.asked.size(), 2U);
  const RequestId first = gate.asked[0].Id();
  const RequestId second = gate.asked[1].Id();
  EXPECT_EQ(first.unit_id, 40);
  EXPECT_EQ(first.transaction_id, 0x1001);
  EXPECT_EQ(first.function_code, 0x03);

  ServerCounters counters = line.session.Counters();
  EXPECT_EQ(counters.deferred, 2U);
  EXPECT_EQ(counters.requests, 0U);
  EXPECT_EQ(counters.replies, 0U);

  // Other requests are served meanwhile
  gate.Decide(RequestDecision::Execute());
  EXPECT_EQ(line.Send(1, kReadRegister0, 0x1003), (Bytes{0x03, 2, 0x11, 0x11}));

  // The answers come in any order, each under the transaction id of its request
  Bytes frame(MbapFraming::kMaxAduSize);
  frame.resize(line.session.EncodeException(second, ExceptionCode::kGatewayTargetDeviceFailedToRespond, frame));
  EXPECT_EQ(frame, (Bytes{0x10, 0x02, 0, 0, 0, 3, 41, 0x86, 0x0B}));

  const Bytes answer{0x03, 2, 0xAB, 0xCD};
  frame.assign(MbapFraming::kMaxAduSize, 0);
  frame.resize(line.session.EncodeReply(first, answer, frame));
  EXPECT_EQ(frame, (Bytes{0x10, 0x01, 0, 0, 0, 5, 40, 0x03, 2, 0xAB, 0xCD}));

  counters = line.session.Counters();
  EXPECT_EQ(counters.replies, 3U);
  EXPECT_EQ(counters.exceptions, 1U);
  EXPECT_EQ(counters.deferred, 2U);
}

TEST(CoreLateReplies, WorkOnASerialLineExceptForBroadcasts) {
  Site site;
  Line<RtuFraming> line(site.units);
  Gate gate;
  line.session.SetOnRequest(&Gate::Ask, &gate);
  gate.Decide(RequestDecision::Later());
  EXPECT_EQ(line.Send(1, kReadRegister0), Bytes{});
  EXPECT_EQ(line.Send(0, kWrite9ToRegister1), Bytes{});
  EXPECT_EQ(site.pump.holding[1], 0) << "put off: nobody has carried it out";
  ASSERT_EQ(gate.asked.size(), 2U);

  Bytes frame(RtuFraming::kMaxAduSize);
  frame.resize(line.session.EncodeReply(gate.asked[0].Id(), Bytes{0x03, 2, 0, 7}, frame));
  EXPECT_EQ(Line<RtuFraming>::Decode(frame, 1, 0), (Bytes{0x03, 2, 0, 7}));

  frame.assign(RtuFraming::kMaxAduSize, 0);
  EXPECT_EQ(line.session.EncodeReply(gate.asked[1].Id(), kWrite9ToRegister1, frame), 0U)
      << "nobody answers a broadcast, however late";
  EXPECT_EQ(line.session.EncodeException(gate.asked[1].Id(), ExceptionCode::kServerDeviceBusy, frame), 0U);
  EXPECT_EQ(line.session.Counters().replies, 1U);
}

TEST(CoreLateReplies, NothingIsEncodedForAReplyThatCannotBeAFrame) {
  ArrayModel model;
  Line<MbapFraming> line(model, 1);
  const RequestId to = {1, 5, 0x03};
  Bytes frame(MbapFraming::kMaxAduSize);
  EXPECT_EQ(line.session.EncodeReply(to, ByteView(), frame), 0U);
  const Bytes too_long(kMaxPduSize + 1, 0x03);
  EXPECT_EQ(line.session.EncodeReply(to, too_long, frame), 0U);
  uint8_t small[4];
  EXPECT_EQ(line.session.EncodeReply(to, kReadRegister0, small), 0U);
  EXPECT_EQ(line.session.Counters().replies, 0U);
}

TEST(CoreLateReplies, AreTraced) {
  struct Recorder {
    static void Trace(void *recorder, const TraceEvent &event) {
      if (event.kind == TraceKind::kSent) {
        static_cast<Recorder *>(recorder)->sent.emplace_back(event.bytes.begin(), event.bytes.end());
      }
    }
    std::vector<Bytes> sent;
  };
  ArrayModel model;
  Line<MbapFraming> line(model, 1);
  Recorder recorder;
  line.session.SetTrace(&Recorder::Trace, &recorder);
  const RequestId to = {1, 5, 0x03};
  Bytes frame(MbapFraming::kMaxAduSize);
  frame.resize(line.session.EncodeReply(to, Bytes{0x03, 2, 0, 7}, frame));
  ASSERT_EQ(recorder.sent.size(), 1U);
  EXPECT_EQ(recorder.sent[0], frame);
}

TEST(CoreServeAdu, ServesAMapOfUnitsWithoutASession) {
  Site site;
  Bytes out(RtuFraming::kMaxAduSize);
  size_t reply_size = 99;
  ServerCounters counters = ServerCounters();
  EXPECT_EQ(ServeAdu<RtuFraming>(site.units, Adu(2, 0, kReadRegister0), out, reply_size, false, &counters),
            ServeResult::kReply);
  EXPECT_EQ(reply_size, 7U);
  EXPECT_EQ(ServeAdu<RtuFraming>(site.units, Adu(3, 0, kReadRegister0), out, reply_size), ServeResult::kIgnored);
  EXPECT_EQ(reply_size, 0U);
  EXPECT_EQ(ServeAdu<RtuFraming>(site.units, Adu(0, 0, kWrite9ToRegister1), out, reply_size, false, &counters),
            ServeResult::kNoReply);

  Gate gate;
  gate.Decide(RequestDecision::Later());
  EXPECT_EQ(
      ServeAdu<RtuFraming>(site.units, Adu(2, 0, kReadRegister0), out, reply_size, false, &counters, &Gate::Ask, &gate),
      ServeResult::kDeferred);
  EXPECT_EQ(reply_size, 0U);
  EXPECT_EQ(counters.requests, 2U);
  EXPECT_EQ(counters.deferred, 1U);
}
