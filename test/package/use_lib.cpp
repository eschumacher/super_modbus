#include "super_modbus/super_modbus.hpp"
int main() {
  supermb::MemoryTransport t(0);
  supermb::AsciiMaster m(t);
  supermb::AsciiSlave s(1);
  return s.Poll(t) ? 1 : 0;
}
