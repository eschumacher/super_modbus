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

add_executable(super_modbus_tests
    test_gtest.cpp
    blocking/test_byte_helpers.cpp
    blocking/test_common_utilities.cpp
    blocking/test_crc16.cpp
    blocking/test_master.cpp
    blocking/test_slave.cpp
    blocking/test_trace.cpp
    core/test_core_framing.cpp
    core/test_core_server.cpp
    core/test_core_units.cpp
    core/test_core_wide.cpp
    core/test_core_client.cpp
    core/test_core_event_client.cpp
    blocking/test_facade_io.cpp
    blocking/test_memory_transport.cpp
    blocking/test_waiting.cpp
    blocking/test_wide.cpp
)
# The target cannot be called run_tests: Visual Studio generators have a built-in RUN_TESTS target, and names differing
# only in case collide there. The program keeps its name.
set_target_properties(super_modbus_tests PROPERTIES OUTPUT_NAME run_tests)
super_modbus_warnings(super_modbus_tests)
if (CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    # GoogleTest's TYPED_TEST_SUITE(name, types) leaves a variadic macro parameter empty, which C++17 does not allow
    # and Clang reports under -Wpedantic
    target_compile_options(super_modbus_tests PRIVATE -Wno-gnu-zero-variadic-macro-arguments)
endif()

# Fails to build if the core stops being usable on small targets: C++11, no exceptions, no RTTI, no warnings
add_library(core_portability_check OBJECT core/portability_check.cpp)
target_link_libraries(core_portability_check PRIVATE ${PROJECT_NAME}-core)
set_target_properties(core_portability_check PROPERTIES CXX_STANDARD 11 CXX_EXTENSIONS OFF)
if (NOT MSVC)
    target_compile_options(core_portability_check PRIVATE
        -fno-exceptions -fno-rtti -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Werror
    )
endif()

target_link_libraries(super_modbus_tests PRIVATE
  gtest_main
  ${PROJECT_NAME}
)

# The transports for real sockets and serial ports, where there are any
if (SUPER_MODBUS_HAS_TRANSPORTS)
    find_package(Threads REQUIRED)
    target_sources(super_modbus_tests PRIVATE
        transports/test_os_transports.cpp
        transports/test_tcp_server.cpp
        transports/test_threads.cpp
        transports/test_udp_server.cpp
    )
    # For the internal header with the RS-485 switching sequence, which is tested against a recorded line
    target_include_directories(super_modbus_tests PRIVATE ${PROJECT_SOURCE_DIR}/src/transports)
    target_link_libraries(super_modbus_tests PRIVATE ${PROJECT_NAME}-transports Threads::Threads)
endif()

include(GoogleTest)
gtest_discover_tests(super_modbus_tests TEST_LIST super_modbus_tests_found)
# What ctest reads after the list of tests: it runs the tests with threads of their own one at a time
set_property(DIRECTORY APPEND PROPERTY TEST_INCLUDE_FILES ${CMAKE_CURRENT_SOURCE_DIR}/run_thread_tests_alone.cmake)

# The fuzz targets without libFuzzer, run over the corpus in fuzz/corpus: whatever compiler and platform runs the
# tests also runs every input the fuzzers found interesting, and the checks the targets make on each
foreach (fuzz_target fuzz_server fuzz_parsers fuzz_event_client fuzz_blocking)
    add_executable(replay_${fuzz_target}
        ${PROJECT_SOURCE_DIR}/fuzz/${fuzz_target}.cpp ${PROJECT_SOURCE_DIR}/fuzz/replay_main.cpp)
    target_link_libraries(replay_${fuzz_target} PRIVATE ${PROJECT_NAME})
    add_test(NAME FuzzCorpus.${fuzz_target}
        COMMAND replay_${fuzz_target} ${PROJECT_SOURCE_DIR}/fuzz/corpus/${fuzz_target})
endforeach()

option(COVERAGE "Enable coverage reporting" OFF)
if (COVERAGE)
    # Only add coverage flags when coverage is explicitly enabled
    target_compile_options(super_modbus_tests PRIVATE --coverage -fprofile-update=atomic -O0)
    target_link_libraries(super_modbus_tests PRIVATE --coverage)
    add_custom_target(coverage-clean ${PROJECT_NAME} PRE_BUILD COMMAND find ${CMAKE_BINARY_DIR} -type f -name '*.gcda' -exec rm {} +)

    include(AddCoverage)
    # Only add coverage for super_modbus_tests - library coverage is produced when tests run
    AddCoverage(super_modbus_tests)
endif()

option(PROFILING "Enable profiling (valgrind, memcheck)" OFF)
if (PROFILING)
    include(AddMemCheck)
    AddMemCheck(super_modbus_tests)

    include(AddCppCheck)
    AddCppCheck(super_modbus_tests)
endif()
