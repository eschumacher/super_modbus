# super_modbus as an ESP-IDF component: the core, the masters and slaves, and the socket transports with the TCP
# server (ESP-IDF's lwIP has the BSD sockets they are written for). The serial-port transport is left out: it is for
# the serial ports of Linux, macOS and Windows.
#
# In a project of your own, copy this directory into its components directory and point SUPER_MODBUS_ROOT at your
# checkout of the library.
set(SUPER_MODBUS_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../../../.." CACHE PATH "The root of the super_modbus checkout")

idf_component_register(
    SRCS
        "${SUPER_MODBUS_ROOT}/src/blocking/master.cpp"
        "${SUPER_MODBUS_ROOT}/src/blocking/polling_transport.cpp"
        "${SUPER_MODBUS_ROOT}/src/blocking/register_bank.cpp"
        "${SUPER_MODBUS_ROOT}/src/blocking/slave.cpp"
        "${SUPER_MODBUS_ROOT}/src/blocking/trace_printer.cpp"
        "${SUPER_MODBUS_ROOT}/src/transports/os_socket.cpp"
        "${SUPER_MODBUS_ROOT}/src/transports/tcp_server.cpp"
        "${SUPER_MODBUS_ROOT}/src/transports/tcp_transport.cpp"
        "${SUPER_MODBUS_ROOT}/src/transports/udp_server.cpp"
        "${SUPER_MODBUS_ROOT}/src/transports/udp_transport.cpp"
    INCLUDE_DIRS "${SUPER_MODBUS_ROOT}/include"
    PRIV_INCLUDE_DIRS "${SUPER_MODBUS_ROOT}/src"
    REQUIRES lwip
)
