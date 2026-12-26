# Fuzz targets (libFuzzer, so Clang only):
#
#   cmake -B build-fuzz -DCMAKE_CXX_COMPILER=clang++ -DBUILD_FUZZERS=ON -DBUILD_TESTS=OFF -DBUILD_EXAMPLES=OFF
#   cmake --build build-fuzz
#   ./build-fuzz/fuzz/fuzz_server -max_total_time=60
#
# A crash writes the input to a crash-* file; pass that file as the argument to run it again.
#
# fuzz/corpus holds, for each target, a small set of inputs that reaches everything the fuzzers have reached so
# far. Give it as a second directory to start from there (the first directory takes what is found):
#
#   mkdir -p found && ./build-fuzz/fuzz/fuzz_server -max_total_time=60 found fuzz/corpus/fuzz_server
#
# The tests replay the corpus on every compiler and platform (test/CMakeLists.txt, replay_main.cpp), and
# scripts/update_fuzz_corpus.sh fuzzes for a while and then reduces the corpus again.

if (NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    message(FATAL_ERROR "BUILD_FUZZERS needs Clang (libFuzzer); the compiler is ${CMAKE_CXX_COMPILER_ID}")
endif()

set(FUZZ_FLAGS -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer -g -O1)

function(add_fuzzer name library)
    add_executable(${name} ${name}.cpp)
    target_link_libraries(${name} PRIVATE ${library})
    target_compile_options(${name} PRIVATE ${FUZZ_FLAGS})
    target_link_options(${name} PRIVATE ${FUZZ_FLAGS})
    super_modbus_warnings(${name})
endfunction()

add_fuzzer(fuzz_server ${PROJECT_NAME}-core)
add_fuzzer(fuzz_parsers ${PROJECT_NAME}-core)
add_fuzzer(fuzz_event_client ${PROJECT_NAME}-core)
add_fuzzer(fuzz_blocking ${PROJECT_NAME}-lib)
