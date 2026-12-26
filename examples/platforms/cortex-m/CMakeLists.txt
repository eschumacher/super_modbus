# A Modbus RTU server on a Cortex-M3, as a project of its own:
#
#   cmake -S examples/platforms/cortex-m -B build-cortex-m
#   cmake --build build-cortex-m
#   ctest --test-dir build-cortex-m --output-on-failure     # needs qemu-system-arm and python3
cmake_minimum_required(VERSION 3.15.0)

# This project is only ever cross-compiled, so the toolchain does not have to be named on the command line
if (NOT CMAKE_TOOLCHAIN_FILE)
    set(CMAKE_TOOLCHAIN_FILE "${CMAKE_CURRENT_LIST_DIR}/toolchain.cmake")
endif()
project(super-modbus-cortex-m LANGUAGES CXX)

# What the firmware may use, in bytes. The size test fails beyond it, so that growth of the library is noticed and
# decided on, not found out by someone whose microcontroller is full. Raise a number only on purpose.
set(FLASH_BUDGET 7168 CACHE STRING "Flash the firmware may use: code and constants")
set(RAM_BUDGET 768 CACHE STRING "RAM the firmware may use for its variables, without the stack")

set(SUPER_MODBUS_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../..")

add_executable(firmware
    # The Modbus server: the same file that runs against a simulated board on a PC
    "${SUPER_MODBUS_ROOT}/examples/core/example_bare_metal.cpp"
    # The board
    board.cpp
    startup.cpp
)
set_target_properties(firmware PROPERTIES SUFFIX .elf CXX_STANDARD 11 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
target_compile_definitions(firmware PRIVATE SUPER_MODBUS_EXAMPLE_ON_TARGET)
# All the library the firmware needs is the core's headers: include/super_modbus/core, which can also be copied alone
target_include_directories(firmware PRIVATE "${SUPER_MODBUS_ROOT}/include")
target_compile_options(firmware PRIVATE
    -Os -fno-exceptions -fno-rtti -ffunction-sections -fdata-sections -fno-use-cxa-atexit -fno-threadsafe-statics
    -Wall -Wextra -Werror
)
target_link_options(firmware PRIVATE
    -nostartfiles -specs=nano.specs -specs=nosys.specs
    "-T${CMAKE_CURRENT_SOURCE_DIR}/lm3s6965.ld"
    -Wl,--gc-sections "-Wl,-Map=$<TARGET_FILE_DIR:firmware>/firmware.map"
)
set_target_properties(firmware PROPERTIES LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/lm3s6965.ld")

find_package(Python3 COMPONENTS Interpreter)
if (Python3_FOUND)
    add_custom_command(TARGET firmware POST_BUILD
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/check_size.py" --size "${CMAKE_SIZE}"
                --report-only $<TARGET_FILE:firmware>
        VERBATIM)

    enable_testing()
    add_test(NAME size_budget
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/check_size.py" --size "${CMAKE_SIZE}"
                --flash ${FLASH_BUDGET} --ram ${RAM_BUDGET} $<TARGET_FILE:firmware>)
    add_test(NAME modbus_in_qemu
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/test_in_qemu.py" $<TARGET_FILE:firmware>)
    set_tests_properties(modbus_in_qemu PROPERTIES TIMEOUT 120)
endif()
