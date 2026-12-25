include(FetchContent)

# GoogleTest
FetchContent_Declare(
    googletest
    GIT_REPOSITORY https://github.com/google/googletest
    GIT_TAG v1.14.0
)
# Recommended by GoogleTest docs to support Windows environments
set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(googletest)
# GoogleTest's headers are not ours to fix: include them as system headers so that our warning flags skip them
foreach (gtest_target gtest gtest_main)
    get_target_property(gtest_includes ${gtest_target} INTERFACE_INCLUDE_DIRECTORIES)
    set_target_properties(${gtest_target} PROPERTIES INTERFACE_SYSTEM_INCLUDE_DIRECTORIES "${gtest_includes}")
endforeach()

add_executable(run_tests
    test_gtest.cpp
    ascii/test_ascii_frame.cpp
    ascii/test_ascii_integration.cpp
    rtu/test_rtu_slave.cpp
    rtu/test_rtu_master.cpp
    rtu/test_new_function_codes.cpp
    rtu/test_remaining_function_codes.cpp
    rtu/test_error_handling.cpp
    rtu/test_edge_cases.cpp
    rtu/test_integration.cpp
    rtu/test_master_integration.cpp
    rtu/test_broadcast.cpp
    rtu/test_fifo_queue.cpp
    rtu/test_event_log.cpp
    rtu/test_rtu_frame_edge_cases.cpp
    rtu/test_rtu_request_edge_cases.cpp
    tcp/test_tcp_frame.cpp
    tcp/test_tcp_master.cpp
    tcp/test_tcp_slave.cpp
    tcp/test_tcp_frame_edge_cases.cpp
    tcp/test_tcp_request_edge_cases.cpp
    common/test_byte_helpers.cpp
    common/test_common_utilities.cpp
    common/test_crc16.cpp
    common/test_master.cpp
    common/test_slave.cpp
    core/test_core_framing.cpp
    core/test_core_server.cpp
    core/test_core_client.cpp
    transport/test_facade_io.cpp
    transport/test_memory_transport.cpp
)
target_include_directories(run_tests PRIVATE ${PROJECT_SOURCE_DIR}/examples)
super_modbus_warnings(run_tests)

# Fails to build if the core stops being usable on small targets: C++11, no exceptions, no RTTI, no warnings
add_library(core_portability_check OBJECT core/portability_check.cpp)
target_link_libraries(core_portability_check PRIVATE ${PROJECT_NAME}-core)
set_target_properties(core_portability_check PROPERTIES CXX_STANDARD 11 CXX_EXTENSIONS OFF)
if (NOT MSVC)
    target_compile_options(core_portability_check PRIVATE
        -fno-exceptions -fno-rtti -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Werror
    )
endif()

target_link_libraries(run_tests PRIVATE
  gtest_main
  ${PROJECT_NAME}-lib
)

include(GoogleTest)
gtest_discover_tests(run_tests)

option(COVERAGE "Enable coverage reporting" OFF)
if (COVERAGE)
    # Only add coverage flags when coverage is explicitly enabled
    target_compile_options(run_tests PRIVATE --coverage -O0)
    target_link_libraries(run_tests PRIVATE --coverage)
    add_custom_target(coverage-clean ${PROJECT_NAME}-lib PRE_BUILD COMMAND find ${CMAKE_BINARY_DIR} -type f -name '*.gcda' -exec rm {} +)

    include(AddCoverage)
    # Only add coverage for run_tests - library coverage is produced when tests run
    AddCoverage(run_tests)
endif()

option(PROFILING "Enable profiling (valgrind, memcheck)" OFF)
if (PROFILING)
    include(AddMemCheck)
    AddMemCheck(run_tests)

    include(AddCppCheck)
    AddCppCheck(run_tests)
endif()
