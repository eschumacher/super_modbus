#include "super_modbus/core/core.hpp"
int main() {
  supermb::core::ClientSession<supermb::core::RtuFraming> c;
  return static_cast<int>(c.BytesWanted()) - 4;
}
