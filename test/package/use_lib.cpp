#include "super_modbus/ascii/ascii_slave.hpp"
#include "super_modbus/ascii/ascii_master.hpp"
#include "super_modbus/transport/memory_transport.hpp"
int main() {
  supermb::MemoryTransport t(0);
  supermb::AsciiMaster m(t);
  supermb::AsciiSlave s(1);
  return s.Poll(t) ? 1 : 0;
}
