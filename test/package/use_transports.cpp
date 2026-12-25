#include "super_modbus/tcp/tcp_master.hpp"
#include "super_modbus/transport/serial_transport.hpp"
#include "super_modbus/transport/tcp_transport.hpp"
#include "super_modbus/transport/udp_transport.hpp"
int main() {
  supermb::TcpListener listener("127.0.0.1", 0);
  supermb::TcpTransport transport = supermb::TcpTransport::Connect("127.0.0.1", listener.Port(), 2000);
  supermb::TcpMaster master(transport);
  supermb::SerialTransport serial;
  supermb::UdpTransport udp;
  return listener.IsOpen() && transport.IsOpen() && !serial.IsOpen() && !udp.IsOpen() ? 0 : 1;
}
