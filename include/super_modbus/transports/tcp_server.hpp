#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include "../core/byte_order.hpp"
#include "../core/data_model.hpp"
#include "../core/server.hpp"
#include "../core/trace.hpp"
#include "tcp_transport.hpp"

/**
 * @file tcp_server.hpp
 * @brief A Modbus TCP server for many clients at once, in one thread.
 *
 * Part of the library `super-modbus-transports`.
 *
 *     supermb::TcpSlave slave(1);
 *     slave.AddHoldingRegisters({0, 100});
 *
 *     supermb::TcpServer server(slave);
 *     if (!server.Listen("0.0.0.0", 502)) { ... }   // the port is taken, or needs privileges
 *     while (running) {
 *       server.Poll(supermb::kWaitForever);         // returns the moment something was served, or on Wake()
 *     }
 *
 * Several devices behind the one address, each under its own unit id:
 *
 *     supermb::TcpServer server;
 *     server.AddUnit(1, pump);                      // a core::DataModel each, or a slave: server.AddUnit(slave)
 *     server.AddUnit(2, tank);
 *
 * RTU over TCP, the frames of a serial line on a TCP connection, as serial-to-Ethernet converters and some gateways
 * and masters speak it:
 *
 *     server.SetFraming(supermb::TcpFraming::kRtu);
 */

namespace supermb {

class SlaveBase;

/** @brief What became of the connections of a TcpServer. */
struct TcpServerStats {
  uint32_t accepted;      ///< Connections taken on
  uint32_t refused;       ///< Turned away by the function given to SetAccept()
  uint32_t closed;        ///< Ended by the client, or failed
  uint32_t not_modbus;    ///< Closed because what arrived was not Modbus TCP
  uint32_t idle;          ///< Closed after SetIdleTimeout() without a request
  uint32_t displaced;     ///< Closed to make room for a new client, see SetMaxClients()
  uint32_t stalled;       ///< Closed because the client stopped taking its replies
  uint32_t disconnected;  ///< Closed by Disconnect()
};

/** @brief A client of a TcpServer: who is at the other end of one connection. */
struct TcpClient {
  uint32_t id;          ///< Counts up from 1 as clients connect; a server never gives the same one twice
  const char *address;  ///< As text, such as "192.168.1.7" or "fe80::1"; "" if it cannot be told. Valid while the
                        ///< client is connected: copy the text to keep it
  uint16_t port;        ///< The port at the client's end
};

/** @brief Which frames a TcpServer reads and writes. */
enum class TcpFraming : uint8_t {
  kMbap,  ///< Modbus TCP: every frame has a header with a transaction id and its length
  /**
   * RTU over TCP: unit id, PDU and CRC, as on a serial line. A frame is found by its function code and its CRC, so
   * bytes that are not Modbus are skipped, not a reason to disconnect; unit id 0 is a broadcast, which every unit
   * carries out and nobody answers.
   */
  kRtu,
  /**
   * ASCII over TCP: a colon, then unit id, PDU and LRC as hexadecimal text, then CR LF, as on a serial line that
   * speaks Modbus ASCII. A frame begins at its colon, so whatever lies between two frames is skipped; unit ids are
   * as with kRtu.
   */
  kAscii,
};

/** @brief The largest frame a TcpServer reads or writes, in any framing: that of Modbus ASCII. */
constexpr size_t kMaxTcpServerFrame = core::AsciiFraming::kMaxAduSize;

/** @brief Why a client of a TcpServer is no longer connected. */
enum class TcpDisconnect : uint8_t {
  kClosed,     ///< The client ended the connection, or it failed
  kNotModbus,  ///< What it sent was not Modbus TCP
  kIdle,       ///< No request for as long as SetIdleTimeout() allows
  kDisplaced,  ///< A new client needed its place, see SetMaxClients()
  kStalled,    ///< It stopped taking its replies
  kByServer    ///< Disconnect(), Close() or Listen()
};

/** @brief What a reply that TcpServer::Reply() sends later needs of its request. */
struct TcpRequestId {
  uint32_t client;          ///< TcpClient::id
  core::RequestId request;  ///< Its unit id, transaction id and function code
};

/** @brief A request as the function given to TcpServer::SetOnRequest() sees it. */
struct TcpRequest {
  TcpClient client;         ///< Who sent it
  uint8_t unit_id;          ///< As the client wrote it
  uint16_t transaction_id;  ///< As the client wrote it; 0 with RTU framing, which has none
  uint8_t function_code;    ///< The first byte of `pdu`
  core::ByteView pdu;       ///< The function code, then its data. Valid during the call only
  bool known;               ///< A unit of this server answers to this id

  /** @brief What to keep of a request that is answered later. */
  [[nodiscard]] TcpRequestId Id() const noexcept {
    return TcpRequestId{client.id, core::RequestId{unit_id, transaction_id, function_code}};
  }
};

/**
 * @brief Listens on a TCP port and serves every client that connects, from one data model or from several, each
 *        under its own unit id.
 *
 * Everything happens inside Poll(), in the thread that calls it: there are no threads, sleeps or locks in here. Poll()
 * waits in the operating system for all clients at once and returns as soon as it has served what arrived, so a
 * request is answered the moment it comes in, however long the wait it was given.
 *
 * A client that sends something other than Modbus TCP is disconnected (with RTU framing, what is not a frame is
 * skipped: see TcpFraming). One that stops reading its replies holds up
 * nobody else: its replies wait, no more of its requests are read, and it is disconnected if that lasts.
 *
 * **Who is asking.** Every client has a number and an address (TcpClient). The functions given to SetAccept(),
 * SetOnDisconnect() and SetOnRequest() are told which client they are called for; inside a trace function and inside
 * your data model, CurrentClient() says whose request is being served.
 *
 * **Threads.** The data model is read and written inside Poll(). If other threads change the same values, give the
 * slave a mutex (SlaveBase::SetMutex()) and hold it around your own access, or lock one inside your own data model.
 * Do not lock a mutex around Poll(): the thread in Poll() would hold it nearly all the time. The server itself, its
 * settings, counters and trace belong to the thread that calls Poll(), with one exception: any thread may call
 * Wake() to have Poll() return, which is how another thread stops the server or hands it work.
 */
class TcpServer {
 public:
  /**
   * @brief Decides whether a client may connect.
   * @return false to turn the client away
   */
  typedef bool (*AcceptFunction)(void *context, const TcpClient &client);

  /** @brief Told of every client that is no longer connected, and why. */
  typedef void (*DisconnectFunction)(void *context, const TcpClient &client, TcpDisconnect why);

  /** @brief Asked about every request before a unit sees it; see SetOnRequest(). */
  typedef core::RequestDecision (*RequestFunction)(void *context, const TcpRequest &request);

  /** @brief Shown every frame just before it is sent, and may change it; see SetOnSend(). */
  typedef void (*SendFunction)(void *context, const TcpClient &client, core::ByteSpan frame, size_t &size);

  /**
   * @brief A server that answers for no unit yet: give it its units with AddUnit().
   * @param order Byte order of register values on the wire; big-endian is what Modbus specifies
   */
  explicit TcpServer(ByteOrder order = ByteOrder::BigEndian);

  /**
   * @brief Serve your own data.
   * @param model Has to outlive the server
   * @param unit_id Answered along with 0 and 255, which TCP clients use for "the device at this address"
   * @param order Byte order of register values on the wire; big-endian is what Modbus specifies
   */
  TcpServer(core::DataModel &model, uint8_t unit_id, ByteOrder order = ByteOrder::BigEndian);

  /**
   * @brief Serve the registers of a slave, such as a TcpSlave, with its unit id, byte order and SetAcceptAnyUnitId().
   *        The slave has to outlive the server. Its own Poll(), counters and trace are not used.
   */
  explicit TcpServer(SlaveBase &slave);

  ~TcpServer();
  TcpServer(const TcpServer &) = delete;
  TcpServer &operator=(const TcpServer &) = delete;

  /**
   * @brief Start listening; a server that is listening already is closed first.
   * @param bind_address "0.0.0.0" or "" for every IPv4 address, "::" for IPv6, "127.0.0.1" for this machine only
   * @param port 502 is the Modbus port and needs privileges on most systems; 0 lets the system choose, see Port()
   * @return false if the port could not be had
   */
  bool Listen(const std::string &bind_address, uint16_t port);

  [[nodiscard]] bool IsOpen() const noexcept;
  /** @brief The port being listened on; 0 if closed. */
  [[nodiscard]] uint16_t Port() const noexcept;
  /** @brief Stop listening and disconnect every client. Not to be called from a function the server calls. */
  void Close();

  /**
   * @brief Have requests for `unit_id` answered from `model`: one more device behind this address.
   *
   * With one unit, the server answers to its id and to 0 and 255, which TCP clients use for "the device at this
   * address". With several, each unit answers to its own id only, and a request for an id that no unit has is not
   * answered, as on a serial line, unless the function given to SetOnRequest() decides otherwise. Units can be
   * added and removed while clients are connected, but not from inside a data model.
   *
   * @param model Has to outlive the server, or be removed first
   * @return false if there is a unit with this id already
   */
  bool AddUnit(uint8_t unit_id, core::DataModel &model);
  /** @brief The same for the registers of a slave, under its unit id and with its byte order. */
  bool AddUnit(SlaveBase &slave);
  /** @return false if there is no unit with this id */
  bool RemoveUnit(uint8_t unit_id);
  /** @brief The number of units this server answers for. */
  [[nodiscard]] size_t Units() const noexcept;

  /**
   * @brief Wait for clients and requests, and serve what comes.
   *
   * Returns once something was dealt with (a request, a new client, one that left), Wake() was called, or the time
   * is up. Call it in a loop; with a `timeout_ms` of 0 it never waits, for a loop that has other work to do.
   *
   * @param timeout_ms The longest wait; kWaitForever has no limit
   * @return The number of requests answered, carried out (broadcasts) or put off by the function given to
   *         SetOnRequest(); negative if the server is not open
   */
  int Poll(uint32_t timeout_ms = 0);

  /**
   * @brief Have Poll() return: the one that is waiting now or, if none is, the next one. For any thread.
   *
   * This is how another thread stops a server that waits without a time limit, or tells it that the answer to a
   * request it put off is ready: set what the thread in Poll() should see, then wake it. Poll() still serves
   * what has arrived before it returns. On POSIX systems it may also be called from a signal handler.
   *
   * A server that listens holds one UDP socket of its own for this, bound to the loopback address; Close() gives
   * it back.
   *
   * @return false if the server cannot be woken: it is not listening, or the system gave it nothing to be woken
   *         with (see CanWake())
   */
  bool Wake() noexcept;
  /** @brief Whether Wake() works. False while the server is closed, and on a system without a loopback address. */
  [[nodiscard]] bool CanWake() const noexcept;

  /** @brief The number of clients connected now. */
  [[nodiscard]] size_t Clients() const noexcept;

  /**
   * @brief The most clients at once; 32 unless set. When one more connects, the client that has been silent the
   *        longest is disconnected for it: the rule of the Modbus TCP implementation guide, which keeps the server
   *        reachable when connections have been left open by clients that are gone.
   */
  void SetMaxClients(size_t max_clients);

  /** @brief Disconnect clients that have sent no request for this long. 0, the default: never. */
  void SetIdleTimeout(uint32_t timeout_ms) noexcept;

  /**
   * @brief Have the operating system find the clients that are gone without having closed their connection, as
   *        TcpTransport::SetKeepAlive() does. On unless turned off: after 60 s of silence, every 10 s, 3 times.
   *        Applies to clients that connect from now on.
   * @param idle_s Seconds without traffic before the first probe; 0 turns it off
   * @param interval_s Seconds between probes
   * @param probes Probes without an answer after which the connection is given up
   */
  void SetKeepAlive(uint32_t idle_s = 60, uint32_t interval_s = 10, uint32_t probes = 3) noexcept;

  /** @brief How long a client may leave its replies untaken before it is disconnected. Default: 5000 ms. */
  void SetWriteTimeout(uint32_t timeout_ms) noexcept;

  /**
   * @brief Speak Modbus TCP (the default) or RTU over TCP. A client keeps the framing the server had when it
   *        connected, so call this before Listen().
   */
  void SetFraming(TcpFraming framing) noexcept;
  [[nodiscard]] TcpFraming GetFraming() const noexcept;

  /**
   * @brief Answer requests for every unit id, not only this server's, 0 and 255. With several units it does
   *        nothing: each answers to its own id. Nor with RTU framing, where a unit id is an address on a line.
   */
  void SetAcceptAnyUnitId(bool accept) noexcept;

  /** @brief Ask `function` about every client that connects; a null function, the default, lets everyone in. */
  void SetAccept(AcceptFunction function, void *context = nullptr) noexcept;

  /**
   * @brief Have `function` told of every client that is no longer connected, and why. It is called from Poll(),
   *        Disconnect() and Close(), not when the server is destroyed while clients are connected.
   */
  void SetOnDisconnect(DisconnectFunction function, void *context = nullptr) noexcept;

  /**
   * @brief The client whose request is being served: for a trace function, and for a data model that has to know
   *        who reads or writes it.
   * @return Null outside of the functions the server calls while it serves a client
   */
  [[nodiscard]] const TcpClient *CurrentClient() const noexcept;

  /**
   * @brief Disconnect a client.
   * @param client_id TcpClient::id
   * @return false if no such client is connected
   */
  bool Disconnect(uint32_t client_id);

  /**
   * @brief Have `function` asked about every request before a unit sees it. It returns what is to be done:
   *
   *     core::RequestDecision::Execute()       go on as if nobody had asked
   *     core::RequestDecision::Refuse(code)    answer with this exception, also for a unit that is not here
   *     core::RequestDecision::Ignore()        do nothing and send nothing
   *     core::RequestDecision::Later()         send nothing now: Reply() or ReplyException() answers it later
   *
   * That is where to log who asks for what, to let only some clients write, and to pass a request on to something
   * that takes its time (a gateway to a serial line) without keeping the other clients waiting. Of the server, the
   * function may call CurrentClient(), Reply(), ReplyException() and Disconnect() only: to answer a request itself
   * at once, it calls Reply() and returns Later(). A null function, the default, has every request carried out.
   */
  void SetOnRequest(RequestFunction function, void *context = nullptr) noexcept;

  /**
   * @brief Answer a request that the function given to SetOnRequest() put off.
   *
   * Call it from the thread that calls Poll(); a thread that has the answer hands it over and calls Wake(). The
   * server does not keep track of what it put off: every call sends a reply.
   *
   * @param to What TcpRequest::Id() gave for the request
   * @param pdu The response PDU: the function code, then its data
   * @return false if the client is gone, or the PDU is empty or too long
   */
  bool Reply(const TcpRequestId &to, core::ByteView pdu);
  /** @brief The same, for a request that turned out to fail: an exception response. */
  bool ReplyException(const TcpRequestId &to, ExceptionCode code);

  /**
   * @brief Have `function` shown every frame just before it is sent, to change it: a tool for testing clients
   *        against a server that misbehaves. A server that behaves does not need it.
   *
   * `frame` holds the frame in its first `size` bytes, and has room for kMaxTcpServerFrame. The
   * function may change the bytes and `size`; with a size of 0 nothing is sent. What it leaves is sent as it is,
   * and is what a trace function sees. The counters count the reply the server made, whatever became of it. Of
   * the server, the function may call CurrentClient() and Disconnect() only.
   */
  void SetOnSend(SendFunction function, void *context = nullptr) noexcept;

  /**
   * @brief Have `function` told all bytes received and every reply, of all clients: with a TracePrinter,
   *        `server.SetTrace(&TracePrinter::Trace, &printer)`. Inside the function, CurrentClient() says whose
   *        bytes they are. A null function turns tracing off.
   */
  void SetTrace(core::TraceFunction function, void *context = nullptr) noexcept;

  /** @brief What all clients together have sent so far, and what became of it. */
  [[nodiscard]] core::ServerCounters Counters() const noexcept;
  /** @brief What became of the connections so far. */
  [[nodiscard]] const TcpServerStats &Stats() const noexcept;
  void ResetCounters() noexcept;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace supermb
