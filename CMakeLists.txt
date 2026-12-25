cmake_minimum_required(VERSION 3.15.0)
project(super-modbus VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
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
    src/super_modbus.cpp
    src/common/master_base.cpp
    src/common/modbus_request.cpp
    src/common/register_bank.cpp
    src/rtu/rtu_slave.cpp
    src/rtu/rtu_frame.cpp
    src/rtu/rtu_master.cpp
    src/ascii/ascii_frame.cpp
    src/ascii/ascii_master.cpp
    src/ascii/ascii_slave.cpp
    src/tcp/tcp_slave.cpp
    src/tcp/tcp_frame.cpp
    src/tcp/tcp_master.cpp
)

add_library(${PROJECT_NAME}::${PROJECT_NAME}-lib ALIAS ${PROJECT_NAME}-lib)
target_compile_features(${PROJECT_NAME}-lib PUBLIC cxx_std_20)
target_link_libraries(${PROJECT_NAME}-lib PUBLIC ${PROJECT_NAME}-core)

target_include_directories(${PROJECT_NAME}-lib
    PRIVATE
    include/super_modbus/
    src/
)

###################################
# Install targets
###################################
install(TARGETS ${PROJECT_NAME}-lib ${PROJECT_NAME}-core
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
# super-modbus executable
###################################
if (SUPER_MODBUS_TOP_LEVEL)
    add_executable(${PROJECT_NAME} main.cpp)

    target_link_libraries(${PROJECT_NAME}
        PRIVATE
        ${PROJECT_NAME}-lib
    )
endif()

###################################
# Examples
###################################
option(BUILD_EXAMPLES "Build example programs" ${SUPER_MODBUS_TOP_LEVEL})
if (BUILD_EXAMPLES)
    # Uses only the portable core, built the way a small embedded target would build it
    add_executable(example_core examples/example_core.cpp)
    target_link_libraries(example_core PRIVATE ${PROJECT_NAME}-core)
    set_target_properties(example_core PROPERTIES CXX_STANDARD 11 CXX_EXTENSIONS OFF)

    add_executable(example_master examples/example_master.cpp)
    target_link_libraries(example_master PRIVATE ${PROJECT_NAME}-lib)

    add_executable(example_slave examples/example_slave.cpp)
    target_link_libraries(example_slave PRIVATE ${PROJECT_NAME}-lib)

    add_executable(example_loopback examples/example_master_slave_loopback.cpp)
    target_link_libraries(example_loopback PRIVATE ${PROJECT_NAME}-lib)

    add_executable(testable_slave examples/testable_slave.cpp)
    target_link_libraries(testable_slave PRIVATE ${PROJECT_NAME}-lib)

    add_executable(testable_tcp_slave examples/testable_tcp_slave.cpp)
    target_link_libraries(testable_tcp_slave PRIVATE ${PROJECT_NAME}-lib)
    target_include_directories(testable_tcp_slave PRIVATE examples/)

    add_executable(example_virtual_port_test examples/example_virtual_port_test.cpp)
    target_link_libraries(example_virtual_port_test PRIVATE ${PROJECT_NAME}-lib)
    target_include_directories(example_virtual_port_test PRIVATE examples/)

    add_executable(test_master_comprehensive examples/test_master_comprehensive.cpp)
    target_link_libraries(test_master_comprehensive PRIVATE ${PROJECT_NAME}-lib)
    target_include_directories(test_master_comprehensive PRIVATE examples/)

    # Note: serial_transport.hpp is a header-only implementation for use in examples
endif()

###################################
# Testing and Coverage
###################################
option(BUILD_TESTS "Build tests" ${SUPER_MODBUS_TOP_LEVEL})
option(COVERAGE "Enable coverage reporting" OFF)
if (BUILD_TESTS)
    if (NOT CMAKE_BUILD_TYPE STREQUAL Debug)
        message(WARNING "Must set CMAKE_BUILD_TYPE to Debug in order to build tests! Tests will not be built.")
    else()
        enable_testing()
        add_subdirectory(test)

        # Only add coverage flags when coverage is explicitly enabled
        if (COVERAGE)
            target_compile_options(${PROJECT_NAME}-lib PRIVATE --coverage -O0)
            target_link_libraries(${PROJECT_NAME}-lib PRIVATE --coverage)
        endif()
    endif()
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
