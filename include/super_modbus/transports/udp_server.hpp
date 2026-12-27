#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include "../blocking/byte_transport.hpp"
#include "../core/byte_order.hpp"
#include "../core/data_model.hpp"
#include "../core/server.hpp"
#include "../core/trace.hpp"

/**
 * @file udp_server.hpp
 * @brief A Modbus server on a UDP port, for any number of clients, in one thread.
 *
 * Part of the library `super-modbus-transports`. Modbus over UDP uses the frames of Modbus TCP, one frame per
 * datagram, and each reply goes back to where its request came from:
 *
 *     supermb::TcpSlave slave(1);
 *     slave.AddHoldingRegisters({0, 100});
 *
 *     supermb::UdpServer server(slave);
 *     if (!server.Bind("0.0.0.0", 502)) { ... }     // the port is taken, or needs privileges
 *     while (running) {
 *       server.Poll(supermb::kWaitForever);         // returns the moment something was served, or on Wake()
 *     }
 *
 * Several devices behind the one address, each under its own unit id:
 *
 *     supermb::UdpServer server;
 *     server.AddUnit(1, pump);                      // a core::DataModel each, or a slave: server.AddUnit(slave)
 *     server.AddUnit(2, tank);
 */

namespace supermb {

class SlaveBase;

/** @brief Who sent a datagram to a UdpServer. */
struct UdpClient {
  const char *address;  ///< As text, such as "192.168.1.7" or "fe80::1"; "" if it cannot be told. Valid until the
                        ///< next datagram is read: copy the text to keep it
  uint16_t port;        ///< The port it was sent from, and the reply goes to
};

/** @brief What a UdpServer has received and sent. */
struct UdpServerStats {
  uint64_t datagrams;  ///< Received, whatever was in them
  uint64_t unsent;     ///< Replies the system did not take: the sender's address was no longer reachable
};

/**
 * @brief A Modbus server on a UDP port.
 *
 * It answers for one unit or for many, as TcpServer does. Call Poll() from one thread, in a loop: it waits in the
 * operating system for the next datagram and returns as soon as it has answered what arrived.
 *
 * UDP has no connections: nothing says that a client has come or gone, a datagram can be lost in either direction,
 * and a client that hears nothing asks again. So a write may be carried out twice. A datagram that does not hold
 * exactly one Modbus TCP frame is not answered.
 *
 * **Threads.** As for TcpServer: the data model is read and written inside Poll(), and the server belongs to the
 * thread that calls Poll(), except for Wake(), which any thread may call.
 */
class UdpServer {
 public:
  /**
   * @brief A server that answers for no unit yet: give it its units with AddUnit().
   * @param order Byte order of register values on the wire; big-endian is what Modbus specifies
   */
  explicit UdpServer(ByteOrder order = ByteOrder::BigEndian);

  /**
   * @brief Serve your own data.
   * @param model Has to outlive the server
   * @param unit_id The unit it answers as; requests for unit 0 and 255 are answered too
   */
  UdpServer(core::DataModel &model, uint8_t unit_id, ByteOrder order = ByteOrder::BigEndian);

  /** @brief Serve the registers of a slave, which has to outlive the server; its unit id and settings are used. */
  explicit UdpServer(SlaveBase &slave);

  ~UdpServer();
  UdpServer(const UdpServer &) = delete;
  UdpServer &operator=(const UdpServer &) = delete;

  /**
   * @brief Open the port.
   * @param bind_address "0.0.0.0" or "" for every IPv4 address, "::" for IPv6, or one address of this machine
   * @param port 0 lets the operating system choose; Port() says which
   * @return false if the port is taken, needs privileges, or the address is not one of this machine's
   */
  bool Bind(const std::string &bind_address, uint16_t port);

  [[nodiscard]] bool IsOpen() const noexcept;
  /** @brief The port the server receives on; 0 if it is closed. */
  [[nodiscard]] uint16_t Port() const noexcept;
  void Close();

  /**
   * @brief Have requests for `unit_id` answered from `model`, which has to outlive the server.
   *
   * With one unit, requests for unit 0 and 255 reach it too, as "the device at this address". With several, each
   * answers to its own id only. Units can be added and removed while the server is open, from the thread that calls
   * Poll().
   *
   * @return false if a unit has that id already
   */
  bool AddUnit(uint8_t unit_id, core::DataModel &model);
  /** @brief The same for a slave, under its own unit id and with its byte order. */
  bool AddUnit(SlaveBase &slave);
  /** @return false if no unit has that id */
  bool RemoveUnit(uint8_t unit_id);
  [[nodiscard]] size_t Units() const noexcept;

  /**
   * @brief Answer the datagrams that have arrived, waiting for the first if none has.
   * @param timeout_ms How long to wait: 0 returns at once, kWaitForever waits until a datagram arrives or Wake()
   *        is called
   * @return The number of requests answered or refused; 0 if none arrived in time; negative if the server is not
   *         open
   */
  int Poll(uint32_t timeout_ms = 0);

  /**
   * @brief Make a Poll() that is waiting return now, or the next one return at once. The only function another
   *        thread, or a signal handler, may call.
   * @return false if the server is not open, or the system has nothing to wake it with (see CanWake())
   */
  bool Wake() noexcept;
  /** @brief Whether Wake() works: it does wherever a UDP socket can be connected to itself, once Bind() worked. */
  [[nodiscard]] bool CanWake() const noexcept;

  /**
   * @brief Answer requests for every unit id, not only this server's, 0 and 255. With several units it does
   *        nothing: each answers to its own id.
   */
  void SetAcceptAnyUnitId(bool accept) noexcept;

  /**
   * @brief Who sent the datagram that is being answered: for a trace function and for your data model, which are
   *        called from inside Poll().
   * @return null outside of that
   */
  [[nodiscard]] const UdpClient *CurrentClient() const noexcept;

  /**
   * @brief Have `function` told every datagram that arrives and every reply that is sent. A null function, the
   *        default, turns tracing off.
   */
  void SetTrace(core::TraceFunction function, void *context = nullptr) noexcept;

  /** @brief What was received, and what became of it. */
  [[nodiscard]] core::ServerCounters Counters() const noexcept;
  [[nodiscard]] const UdpServerStats &Stats() const noexcept;
  void ResetCounters() noexcept;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace supermb
