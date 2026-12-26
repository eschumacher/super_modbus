/**
 * @file replay_main.cpp
 * @brief Runs a fuzz target over stored inputs, without libFuzzer and so with any compiler
 *
 *   replay_fuzz_server fuzz/corpus/fuzz_server        # every file in the directory
 *   replay_fuzz_server crash-1a2b3c                   # or single files
 *
 * A target stops the program when one of its checks fails; the last name printed is the input that did it.
 */

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <vector>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int main(int argc, char *argv[]) {
  std::vector<std::filesystem::path> files;
  for (int i = 1; i < argc; ++i) {
    std::error_code error;
    if (std::filesystem::is_directory(argv[i], error)) {
      for (const auto &entry : std::filesystem::directory_iterator(argv[i])) {
        if (entry.is_regular_file()) {
          files.push_back(entry.path());
        }
      }
    } else {
      files.emplace_back(argv[i]);
    }
  }
  if (files.empty()) {
    std::fprintf(stderr, "usage: %s <file or directory>...   (nothing to run)\n", argv[0]);
    return 2;
  }
  for (const std::filesystem::path &file : files) {
    std::ifstream stream(file, std::ios::binary);
    if (!stream) {
      std::fprintf(stderr, "cannot read %s\n", file.string().c_str());
      return 2;
    }
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
    std::printf("%s\n", file.filename().string().c_str());
    std::fflush(stdout);
    const size_t size = bytes.size();
    bytes.push_back(0);  // so that an empty input has an address too
    (void)LLVMFuzzerTestOneInput(bytes.data(), size);
  }
  std::printf("%zu inputs\n", files.size());
  return 0;
}
