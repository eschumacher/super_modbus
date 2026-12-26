#include "super_modbus/transports.hpp"
int main() {
  supermb::TcpListener listener("127.0.0.1", 0);
  supermb::TcpTransport transport = supermb::TcpTransport::Connect("127.0.0.1", listener.Port(), 2000);
  supermb::TcpMaster master(transport);
  supermb::SerialTransport serial;
  supermb::UdpTransport udp;
  return listener.IsOpen() && transport.IsOpen() && !serial.IsOpen() && !udp.IsOpen() ? 0 : 1;
}
