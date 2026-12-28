cmake_minimum_required(VERSION 3.15.0)
project(super-modbus VERSION 0.4.0 LANGUAGES C CXX)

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
# The three layers
###############################
# Each layer builds on the one before it, and each is a target of its own:
#
#   super-modbus::core           include/super_modbus/core         all of Modbus, without I/O: header-only C++11
#   super-modbus::super-modbus   include/super_modbus/blocking     masters and slaves over any ByteTransport
#   super-modbus::transports     include/super_modbus/transports   sockets, serial ports and a TCP server
#
# Static libraries unless BUILD_SHARED_LIBS is on.

# Shared libraries carry the version; before 1.0 a new minor version may change the ABI
if (PROJECT_VERSION_MAJOR EQUAL 0)
    set(SUPER_MODBUS_SOVERSION "${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}")
else()
    set(SUPER_MODBUS_SOVERSION "${PROJECT_VERSION_MAJOR}")
endif()

# Portable core: header-only C++11 with no dependencies, usable on its own (e.g. on a microcontroller)
add_library(${PROJECT_NAME}-core INTERFACE)
add_library(${PROJECT_NAME}::core ALIAS ${PROJECT_NAME}-core)
set_target_properties(${PROJECT_NAME}-core PROPERTIES EXPORT_NAME core)
target_compile_features(${PROJECT_NAME}-core INTERFACE cxx_std_11)
target_include_directories(${PROJECT_NAME}-core
    INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)

# Blocking masters and slaves (C++17), over a transport of yours or one of those below
add_library(${PROJECT_NAME}
    src/blocking/master.cpp
    src/blocking/polling_transport.cpp
    src/blocking/register_bank.cpp
    src/blocking/slave.cpp
    src/blocking/trace_printer.cpp
)
add_library(${PROJECT_NAME}::${PROJECT_NAME} ALIAS ${PROJECT_NAME})
set_target_properties(${PROJECT_NAME} PROPERTIES
    VERSION ${PROJECT_VERSION}
    SOVERSION ${SUPER_MODBUS_SOVERSION}
    WINDOWS_EXPORT_ALL_SYMBOLS ON
)
target_compile_features(${PROJECT_NAME} PUBLIC cxx_std_17)
target_link_libraries(${PROJECT_NAME} PUBLIC ${PROJECT_NAME}-core)
target_include_directories(${PROJECT_NAME} PRIVATE src/)
super_modbus_warnings(${PROJECT_NAME})

# TCP, UDP and serial-port transports and the TCP server, for the systems that have sockets and serial ports. A
# library of their own, so that the layers above stay free of any operating system.
option(SUPER_MODBUS_TRANSPORTS "Build the TCP, UDP and serial transports (Linux, macOS, BSD, Windows)" ON)
set(SUPER_MODBUS_INSTALL_TARGETS ${PROJECT_NAME} ${PROJECT_NAME}-core)
if (SUPER_MODBUS_TRANSPORTS AND (WIN32 OR UNIX))
    add_library(${PROJECT_NAME}-transports
        src/transports/os_socket.cpp
        src/transports/tcp_server.cpp
        src/transports/tcp_transport.cpp
        src/transports/udp_server.cpp
        src/transports/udp_transport.cpp
    )
    if (WIN32)
        target_sources(${PROJECT_NAME}-transports PRIVATE src/transports/serial_windows.cpp)
        target_link_libraries(${PROJECT_NAME}-transports PUBLIC ws2_32)
    else()
        target_sources(${PROJECT_NAME}-transports PRIVATE src/transports/serial_posix.cpp)
    endif()
    add_library(${PROJECT_NAME}::transports ALIAS ${PROJECT_NAME}-transports)
    set_target_properties(${PROJECT_NAME}-transports PROPERTIES
        EXPORT_NAME transports
        VERSION ${PROJECT_VERSION}
        SOVERSION ${SUPER_MODBUS_SOVERSION}
        WINDOWS_EXPORT_ALL_SYMBOLS ON
    )
    target_link_libraries(${PROJECT_NAME}-transports PUBLIC ${PROJECT_NAME})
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

# For pkg-config, one file per layer: `pkg-config --cflags --libs super-modbus-transports` and the like
set(SUPER_MODBUS_PC_FILES super-modbus-core super-modbus)
if (SUPER_MODBUS_HAS_TRANSPORTS)
    list(APPEND SUPER_MODBUS_PC_FILES super-modbus-transports)
endif()
if (WIN32)
    set(SUPER_MODBUS_PC_SYSTEM_LIBS "-lws2_32")
else()
    set(SUPER_MODBUS_PC_SYSTEM_LIBS "")
endif()
# The prefix relative to where the files are installed, so that the installation can be moved: one ".." for each
# directory of "lib/pkgconfig". (As text: file(RELATIVE_PATH) wants full paths, which look different on Windows.)
string(REGEX REPLACE "[^/]+" ".." SUPER_MODBUS_PC_PREFIX "${CMAKE_INSTALL_LIBDIR}/pkgconfig")
foreach (pc ${SUPER_MODBUS_PC_FILES})
    configure_file(cmake/pkgconfig/${pc}.pc.in "${CMAKE_CURRENT_BINARY_DIR}/${pc}.pc" @ONLY)
    install(FILES "${CMAKE_CURRENT_BINARY_DIR}/${pc}.pc" DESTINATION ${CMAKE_INSTALL_LIBDIR}/pkgconfig)
endforeach()

###################################
# Examples
###################################
# One directory per layer, and tools/ for the programs that the test scripts run against other Modbus software
option(BUILD_EXAMPLES "Build the example programs and the test tools" ${SUPER_MODBUS_TOP_LEVEL})
if (BUILD_EXAMPLES)
    # examples/core: only the portable core, built the way a small embedded target would build it
    set(SUPER_MODBUS_CORE_EXAMPLES example_core example_bare_metal)
    if (CMAKE_SYSTEM_NAME STREQUAL "Linux")
        # These two run their own poll() loop around the core, to show how that is done
        list(APPEND SUPER_MODBUS_CORE_EXAMPLES example_event_loop example_core_tcp_server)
    endif()
    foreach (example ${SUPER_MODBUS_CORE_EXAMPLES})
        add_executable(${example} examples/core/${example}.cpp)
        target_link_libraries(${example} PRIVATE ${PROJECT_NAME}-core)
        set_target_properties(${example} PROPERTIES CXX_STANDARD 11 CXX_EXTENSIONS OFF)
        super_modbus_warnings(${example})
    endforeach()

    # examples/blocking: masters and slaves over a transport that is not the library's
    add_executable(example_loopback examples/blocking/example_master_slave_loopback.cpp)
    add_executable(example_enron examples/blocking/example_enron.cpp)
    foreach (example example_loopback example_enron)
        target_link_libraries(${example} PRIVATE ${PROJECT_NAME})
        super_modbus_warnings(${example})
    endforeach()

    if (SUPER_MODBUS_HAS_TRANSPORTS)
        # examples/transports: complete programs on the library's own sockets and serial ports
        set(SUPER_MODBUS_TRANSPORT_EXAMPLES
            example_master example_slave example_tcp_server example_tcp_units example_udp_server)
        if (CMAKE_SYSTEM_NAME STREQUAL "Linux")
            list(APPEND SUPER_MODBUS_TRANSPORT_EXAMPLES example_gateway)  # shows itself on a pseudo-terminal
        endif()
        foreach (example ${SUPER_MODBUS_TRANSPORT_EXAMPLES})
            add_executable(${example} examples/transports/${example}.cpp)
            target_link_libraries(${example} PRIVATE ${PROJECT_NAME}-transports)
            super_modbus_warnings(${example})
        endforeach()

        foreach (tool testable_slave testable_tcp_slave example_virtual_port_test test_master_comprehensive soak)
            add_executable(${tool} tools/${tool}.cpp)
            target_link_libraries(${tool} PRIVATE ${PROJECT_NAME}-transports)
            super_modbus_warnings(${tool})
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
        # Counted atomically: tests run library code in several threads at once, and counts that lose updates make
        # the report tools give up
        target_compile_options(${PROJECT_NAME} PRIVATE --coverage -fprofile-update=atomic -O0)
        target_link_libraries(${PROJECT_NAME} PRIVATE --coverage)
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
