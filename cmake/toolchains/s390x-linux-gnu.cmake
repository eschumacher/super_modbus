# Cross-compile for s390x Linux, a big-endian 64-bit target, and run the result under QEMU's user-mode emulation.
#
# Most development machines and all CI runners are little-endian, so this is how byte-order mistakes in the
# library show up: registers are big-endian on the wire, and code that happens to work on a little-endian host
# can be wrong on a big-endian one (and the other way round).
#
#   sudo apt-get install g++-s390x-linux-gnu qemu-user
#   cmake -S . -B build-s390x -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/s390x-linux-gnu.cmake -DBUILD_TESTS=ON
#   cmake --build build-s390x -j
#   ctest --test-dir build-s390x        # runs each test through qemu-s390x
#
# CI adds -DSUPER_MODBUS_TRANSPORTS=OFF: the emulation translates system calls, and what sockets and serial ports
# do under it says more about the emulation than about the library's byte order.

set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR s390x)

set(CMAKE_C_COMPILER s390x-linux-gnu-gcc)
set(CMAKE_CXX_COMPILER s390x-linux-gnu-g++)

set(CMAKE_FIND_ROOT_PATH /usr/s390x-linux-gnu)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)

# With this, CMake runs test programs (and GoogleTest's discovery of the tests in them) through the emulator
set(CMAKE_CROSSCOMPILING_EMULATOR qemu-s390x -L /usr/s390x-linux-gnu)
