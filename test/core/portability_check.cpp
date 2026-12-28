// Instantiates the whole core. Compiled as C++11 without exceptions or RTTI; see test/CMakeLists.txt.
#include "super_modbus/core/core.hpp"

namespace supermb {
namespace core {

template class ServerSession<RtuFraming>;
template class ServerSession<AsciiFraming>;
template class ServerSession<MbapFraming>;
template class Client<RtuFraming>;
template class Client<AsciiFraming>;
template class Client<MbapFraming>;
template class Client<MbapFraming, 1>;

template class UnitTable<1>;
template class UnitTable<4>;

/** @brief Asked about every request; does each of the things a request function can do. */
inline RequestDecision AskAboutRequest(void * /*context*/, const RequestInfo &request) {
  if (request.broadcast) {
    return RequestDecision::Ignore();
  }
  if (!request.known) {
    return RequestDecision::Refuse(ExceptionCode::kGatewayPathUnavailable);
  }
  return request.function_code == 0x03 ? RequestDecision::Later() : RequestDecision::Execute();
}

/** @brief Several units behind one session, with a request function and a reply given later. */
template <typename Framing>
size_t UseUnits(DataModel &first, DataModel &second) {
  UnitTable<4> units;
  (void)units.Add(1, first);
  (void)units.Add(2, second);
  (void)units.Remove(2);
  ServerSession<Framing> session(units);
  session.SetOnRequest(&AskAboutRequest);
  uint8_t out[Framing::kMaxAduSize];
  const uint8_t bytes[4] = {1, 3, 0, 0};
  ByteView in(bytes, sizeof(bytes));
  size_t sent = session.Process(in, out);
  const RequestId to = {1, 0, 0x03};
  sent += session.EncodeReply(to, ByteView(bytes + 1, 3), out);
  sent += session.EncodeException(to, ExceptionCode::kServerDeviceBusy, out);
  size_t reply_size = 0;
  (void)ServeAdu<Framing>(units, Adu(1, 0, ByteView(bytes + 1, 3)), out, reply_size);
  return sent + reply_size + units.size();
}

template size_t UseUnits<RtuFraming>(DataModel &, DataModel &);
template size_t UseUnits<AsciiFraming>(DataModel &, DataModel &);
template size_t UseUnits<MbapFraming>(DataModel &, DataModel &);

// Everything that is not a member of a class template
inline Status UseEventClient() {
  Client<RtuFraming> client;
  uint8_t tx[RtuFraming::kMaxAduSize];
  const uint16_t values[2] = {1, 2};
  const uint32_t wide_values[2] = {FloatToBits(1.5F), 2};
  const bool bits[2] = {true, false};
  const FileRecordRef records[1] = {{4, 1, 2}};
  const Request requests[] = {
      Request::ReadCoils(1, 0, 1),
      Request::ReadDiscreteInputs(1, 0, 1),
      Request::ReadHoldingRegisters(1, 0, 1),
      Request::ReadInputRegisters(1, 0, 1),
      Request::WriteSingleCoil(1, 0, true),
      Request::WriteSingleRegister(1, 0, 1),
      Request::WriteMultipleCoils(1, 0, bits),
      Request::WriteMultipleRegisters(1, 0, values),
      Request::MaskWriteRegister(1, 0, 1, 2),
      Request::ReadWriteRegisters(1, 0, 1, 0, values),
      Request::ReadFifoQueue(1, 0),
      Request::ReadExceptionStatus(1),
      Request::Diagnostics(1, 0),
      Request::GetCommEventCounter(1),
      Request::GetCommEventLog(1),
      Request::ReportServerId(1),
      Request::ReadFileRecords(1, records),
      Request::WriteFileRecord(1, 4, 1, values),
      Request::ReadDeviceIdentification(1),
      Request::ReadDeviceIdentification(1, DeviceIdCode::kIndividual, device_id::kProductCode),
      Request::Pdu(1, ByteView(tx, 1)),
      Request::ReadWideHoldingRegisters(1, 7001, 1),
      Request::ReadWideInputRegisters(1, 7001, 1),
      Request::WriteSingleWideRegister(1, 7001, 1, WordOrder::LowWordFirst),
      Request::WriteMultipleWideRegisters(1, 7001, wide_values),
  };
  Reply reply;
  for (size_t i = 0; i < sizeof(requests) / sizeof(requests[0]); ++i) {
    (void)client.Start(requests[i], tx, 0);
    client.Abort();
    ByteView nothing;
    (void)client.Poll(nothing, 0, reply);
    uint16_t status_word = 0;
    uint16_t event_count = 0;
    (void)reply.Registers();
    (void)reply.WideRegisters().size();
    (void)reply.Bits();
    (void)reply.Data();
    (void)reply.ExceptionStatus();
    (void)reply.EventCounter(status_word, event_count);
    DeviceId id = reply.DeviceId();
    uint8_t object_id = 0;
    ByteView value;
    (void)id.Next(object_id, value);
    (void)DeviceIdText("text");
  }
  return reply.status;
}

}  // namespace core
}  // namespace supermb
