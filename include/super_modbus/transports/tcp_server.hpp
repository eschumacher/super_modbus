#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include "../core/byte_order.hpp"
#include "../core/data_model.hpp"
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
 *       server.Poll(100);                           // returns the moment something was served
 *     }
 */

namespace supermb {

class SlaveBase;

/** @brief What became of the connections of a TcpServer. */
struct TcpServerStats {
  uint32_t accepted;    ///< Connections taken on
  uint32_t refused;     ///< Turned away by the function given to SetAccept()
  uint32_t closed;      ///< Ended by the client, or failed
  uint32_t not_modbus;  ///< Closed because what arrived was not Modbus TCP
  uint32_t idle;        ///< Closed after SetIdleTimeout() without a request
  uint32_t displaced;   ///< Closed to make room for a new client, see SetMaxClients()
  uint32_t stalled;     ///< Closed because the client stopped taking its replies
};

/**
 * @brief Listens on a TCP port and serves every client that connects, from one data model.
 *
 * Everything happens inside Poll(), in the thread that calls it: there are no threads, sleeps or locks in here. Poll()
 * waits in the operating system for all clients at once and returns as soon as it has served what arrived, so a
 * request is answered the moment it comes in, however long the wait it was given.
 *
 * A client that sends something other than Modbus TCP is disconnected. One that stops reading its replies holds up
 * nobody else: its replies wait, no more of its requests are read, and it is disconnected if that lasts.
 *
 * **Threads.** The data model is read and written inside Poll(). If other threads change the same values, give the
 * slave a mutex (SlaveBase::SetMutex()) and hold it around your own access, or lock one inside your own data model.
 * Do not lock a mutex around Poll(): the thread in Poll() would hold it nearly all the time. The server itself, its
 * settings, counters and trace belong to the thread that calls Poll().
 */
class TcpServer {
 public:
  /**
   * @brief Decides whether a client may connect.
   * @param address The client's address as text, such as "192.168.1.7" or "fe80::1"
   * @return false to turn the client away
   */
  typedef bool (*AcceptFunction)(void *context, const char *address, uint16_t port);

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
  /** @brief Stop listening and disconnect every client. */
  void Close() noexcept;

  /**
   * @brief Wait for clients and requests, and serve what comes.
   *
   * Returns once something was dealt with (a request, a new client, one that left) or the time is up. Call it in a
   * loop; with a `timeout_ms` of 0 it never waits, for a loop that has other work to do.
   *
   * @param timeout_ms The longest wait; kWaitForever has no limit
   * @return The number of requests answered or, for broadcasts, carried out; negative if the server is not open
   */
  int Poll(uint32_t timeout_ms = 0);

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

  /** @brief Answer requests for every unit id, not only this server's, 0 and 255. */
  void SetAcceptAnyUnitId(bool accept) noexcept;

  /** @brief Ask `function` about every client that connects; a null function, the default, lets everyone in. */
  void SetAccept(AcceptFunction function, void *context = nullptr) noexcept;

  /**
   * @brief Have `function` told all bytes received and every reply, of all clients: with a TracePrinter,
   *        `server.SetTrace(&TracePrinter::Trace, &printer)`. A null function turns tracing off.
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
