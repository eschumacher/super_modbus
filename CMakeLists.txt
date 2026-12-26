cmake_minimum_required(VERSION 3.15.0)
project(super-modbus VERSION 0.3.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
list(APPEND CMAKE_MODULE_PATH "${PROJECT_SOURCE_DIR}/cmake")

# When added to another project with add_subdirectory()/FetchContent, only the libraries are built by default
if (CMAKE_SOURCE_DIR STREQUAL PROJECT_SOURCE_DIR)
    set(SUPER_MODBUS_TOP_LEVEL ON)
    include(CTest)
else()
    set(SUPER_MODBUS_TOP_LEVEL OFF)
endif()

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

# Strict warnings for this project's own code only: third-party code (GoogleTest) is not ours to keep warning-free
option(SUPER_MODBUS_WARNINGS_AS_ERRORS "Build the library, tests and examples with warnings as errors" OFF)
function(super_modbus_warnings target)
    if (SUPER_MODBUS_WARNINGS_AS_ERRORS)
        if (MSVC)
            target_compile_options(${target} PRIVATE /W4 /WX)
        else()
            target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -Werror)
        endif()
    endif()
endfunction()

###############################
# super-modbus-core
###############################
# Portable core: header-only C++11 with no dependencies, usable on its own (e.g. on a microcontroller)
add_library(${PROJECT_NAME}-core INTERFACE)
add_library(${PROJECT_NAME}::${PROJECT_NAME}-core ALIAS ${PROJECT_NAME}-core)
target_compile_features(${PROJECT_NAME}-core INTERFACE cxx_std_11)
target_include_directories(${PROJECT_NAME}-core
    INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)

###############################
# super-modbus-lib
###############################
add_library(${PROJECT_NAME}-lib
    STATIC
    src/common/master_base.cpp
    src/common/register_bank.cpp
    src/common/slave_base.cpp
    src/common/trace_printer.cpp
    src/transport/polling_transport.cpp
)

add_library(${PROJECT_NAME}::${PROJECT_NAME}-lib ALIAS ${PROJECT_NAME}-lib)
target_compile_features(${PROJECT_NAME}-lib PUBLIC cxx_std_17)
target_link_libraries(${PROJECT_NAME}-lib PUBLIC ${PROJECT_NAME}-core)

target_include_directories(${PROJECT_NAME}-lib
    PRIVATE
    include/super_modbus/
    src/
)
super_modbus_warnings(${PROJECT_NAME}-lib)

###############################
# super-modbus-transports
###############################
# TCP, UDP and serial-port transports for the systems that have them. They are a library of their own so that
# the Modbus classes above stay free of any operating system.
option(SUPER_MODBUS_TRANSPORTS "Build the TCP, UDP and serial transports (Linux, macOS, BSD, Windows)" ON)
set(SUPER_MODBUS_INSTALL_TARGETS ${PROJECT_NAME}-lib ${PROJECT_NAME}-core)
if (SUPER_MODBUS_TRANSPORTS AND (WIN32 OR UNIX))
    add_library(${PROJECT_NAME}-transports
        STATIC
        src/transport/os_socket.cpp
        src/transport/tcp_transport.cpp
        src/transport/udp_transport.cpp
    )
    if (WIN32)
        target_sources(${PROJECT_NAME}-transports PRIVATE src/transport/serial_windows.cpp)
        target_link_libraries(${PROJECT_NAME}-transports PUBLIC ws2_32)
    else()
        target_sources(${PROJECT_NAME}-transports PRIVATE src/transport/serial_posix.cpp)
    endif()
    add_library(${PROJECT_NAME}::${PROJECT_NAME}-transports ALIAS ${PROJECT_NAME}-transports)
    target_link_libraries(${PROJECT_NAME}-transports PUBLIC ${PROJECT_NAME}-lib)
    target_include_directories(${PROJECT_NAME}-transports PRIVATE src/)
    super_modbus_warnings(${PROJECT_NAME}-transports)
    list(APPEND SUPER_MODBUS_INSTALL_TARGETS ${PROJECT_NAME}-transports)
    set(SUPER_MODBUS_HAS_TRANSPORTS ON)
else()
    set(SUPER_MODBUS_HAS_TRANSPORTS OFF)
endif()

###################################
# Install targets
###################################
install(TARGETS ${SUPER_MODBUS_INSTALL_TARGETS}
    EXPORT super-modbus-targets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    INCLUDES DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
)

install(DIRECTORY include/
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
    FILES_MATCHING
    PATTERN "*.hpp"
    PATTERN "*.h"
)

install(EXPORT super-modbus-targets
    FILE super-modbus-targets.cmake
    NAMESPACE super-modbus::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/super-modbus
)

# For find_package(super-modbus). The package has no dependencies, so the exported targets are the whole config.
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/super-modbus-config.cmake"
    "include(\"\${CMAKE_CURRENT_LIST_DIR}/super-modbus-targets.cmake\")\n"
)
write_basic_package_version_file("${CMAKE_CURRENT_BINARY_DIR}/super-modbus-config-version.cmake"
    COMPATIBILITY SameMinorVersion
)
install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/super-modbus-config.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/super-modbus-config-version.cmake"
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/super-modbus
)

###################################
# Examples
###################################
option(BUILD_EXAMPLES "Build example programs" ${SUPER_MODBUS_TOP_LEVEL})
if (BUILD_EXAMPLES)
    # Uses only the portable core, built the way a small embedded target would build it
    add_executable(example_core examples/example_core.cpp)
    target_link_libraries(example_core PRIVATE ${PROJECT_NAME}-core)
    set_target_properties(example_core PROPERTIES CXX_STANDARD 11 CXX_EXTENSIONS OFF)
    super_modbus_warnings(example_core)

    # The same core in the shape it takes on a microcontroller: interrupts, a tick counter and a main loop
    add_executable(example_bare_metal examples/example_bare_metal.cpp)
    target_link_libraries(example_bare_metal PRIVATE ${PROJECT_NAME}-core)
    set_target_properties(example_bare_metal PROPERTIES CXX_STANDARD 11 CXX_EXTENSIONS OFF)
    super_modbus_warnings(example_bare_metal)

    add_executable(example_loopback examples/example_master_slave_loopback.cpp)
    target_link_libraries(example_loopback PRIVATE ${PROJECT_NAME}-lib)
    super_modbus_warnings(example_loopback)

    # These two run their own poll() loop around the core, to show how that is done
    if (CMAKE_SYSTEM_NAME STREQUAL "Linux")
        add_executable(example_event_loop examples/example_event_loop.cpp)
        target_link_libraries(example_event_loop PRIVATE ${PROJECT_NAME}-core)
        set_target_properties(example_event_loop PROPERTIES CXX_STANDARD 11 CXX_EXTENSIONS OFF)
        super_modbus_warnings(example_event_loop)

        add_executable(example_tcp_server examples/example_tcp_server.cpp)
        target_link_libraries(example_tcp_server PRIVATE ${PROJECT_NAME}-core)
        set_target_properties(example_tcp_server PROPERTIES CXX_STANDARD 11 CXX_EXTENSIONS OFF)
        super_modbus_warnings(example_tcp_server)
    endif()

    # An event loop around the core again, with the library's transports for the sockets and the serial port
    if (SUPER_MODBUS_HAS_TRANSPORTS AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
        add_executable(example_gateway examples/example_gateway.cpp)
        target_link_libraries(example_gateway PRIVATE ${PROJECT_NAME}-transports)
        super_modbus_warnings(example_gateway)
    endif()

    # The blocking classes over the library's own TCP and serial transports
    if (SUPER_MODBUS_HAS_TRANSPORTS)
        foreach (example example_master example_slave testable_slave testable_tcp_slave example_virtual_port_test
                         test_master_comprehensive)
            add_executable(${example} examples/${example}.cpp)
            target_link_libraries(${example} PRIVATE ${PROJECT_NAME}-transports)
            super_modbus_warnings(${example})
        endforeach()
    endif()
endif()

###################################
# Testing and Coverage
###################################
option(BUILD_TESTS "Build tests" ${SUPER_MODBUS_TOP_LEVEL})
option(COVERAGE "Enable coverage reporting" OFF)
if (BUILD_TESTS)
    # In every build type: optimised builds are where undefined behaviour shows, and where the library is used
    enable_testing()
    add_subdirectory(test)

    # Only add coverage flags when coverage is explicitly enabled
    if (COVERAGE)
        target_compile_options(${PROJECT_NAME}-lib PRIVATE --coverage -O0)
        target_link_libraries(${PROJECT_NAME}-lib PRIVATE --coverage)
    endif()
endif()

###################################
# Fuzzing
###################################
option(BUILD_FUZZERS "Build the libFuzzer targets in fuzz/ (needs Clang)" OFF)
if (BUILD_FUZZERS)
    add_subdirectory(fuzz)
endif()

###################################
# Benchmarks
###################################
option(BUILD_BENCHMARKS "Build the latency benchmark in bench/ (Linux)" OFF)
if (BUILD_BENCHMARKS)
    add_executable(bench_latency bench/bench_latency.cpp)
    target_link_libraries(bench_latency PRIVATE ${PROJECT_NAME}-transports)
    super_modbus_warnings(bench_latency)
endif()

###############################
# CPack
###############################
set(CPACK_PROJECT_NAME ${PROJECT_NAME})
set(CPACK_PROJECT_VERSION ${PROJECT_VERSION})
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Modern C++ Modbus library (RTU, TCP, ASCII, UDP)")
set(CPACK_PACKAGE_VENDOR "Super Modbus")

if (SUPER_MODBUS_TOP_LEVEL)
    include(CPack)
endif()
