# A stand-alone project that uses the library the two ways other projects do:
#   cmake -S test/package -B out -DCMAKE_PREFIX_PATH=<install prefix>       find_package()
#   cmake -S test/package -B out -DSUPER_MODBUS_SOURCE_DIR=<this checkout>  add_subdirectory()
cmake_minimum_required(VERSION 3.15)
project(super-modbus-package-test CXX)

if (SUPER_MODBUS_SOURCE_DIR)
    add_subdirectory(${SUPER_MODBUS_SOURCE_DIR} super_modbus)
else()
    find_package(super-modbus REQUIRED)
endif()

add_executable(use_lib use_lib.cpp)
target_link_libraries(use_lib PRIVATE super-modbus::super-modbus-lib)

add_executable(use_core use_core.cpp)
target_link_libraries(use_core PRIVATE super-modbus::super-modbus-core)
set_target_properties(use_core PROPERTIES CXX_STANDARD 11)

# The TCP, UDP and serial transports exist where the operating system has them
if (TARGET super-modbus::super-modbus-transports)
    add_executable(use_transports use_transports.cpp)
    target_link_libraries(use_transports PRIVATE super-modbus::super-modbus-transports)
endif()
