// Instantiates the whole core. Compiled as C++11 without exceptions or RTTI; see test/CMakeLists.txt.
#include "super_modbus/core/core.hpp"

namespace supermb {
namespace core {

template class ServerSession<RtuFraming>;
template class ServerSession<AsciiFraming>;
template class ServerSession<MbapFraming>;
template class ClientSession<RtuFraming>;
template class ClientSession<AsciiFraming>;
template class ClientSession<MbapFraming>;

}  // namespace core
}  // namespace supermb
