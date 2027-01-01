// The main program of a fuzz target in a build without the fuzzing engine
// (docs/fuzzing.md). It passes each input to the target once.
//
//   fuzz_zip tests/fuzz/inputs/zip        every file in the directory
//   fuzz_zip some-file another-file       only these files
//
// It exits with 0 if the target found no fault, and with 2 if there are no
// inputs or it cannot read one. A target that finds a fault prints it and
// aborts the program. The program prints each input's name before it runs that
// input, so the last name is the input that failed.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <system_error>
#include <vector>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size);

namespace {

// Returns the files that the arguments name. For a directory, returns the files
// in it, sorted by name.
std::vector<std::filesystem::path> InputsNamedBy(int argc, char** argv) {
  std::vector<std::filesystem::path> inputs;
  for (int i = 1; i < argc; ++i) {
    const std::filesystem::path path(argv[i]);
    std::error_code error;
    if (!std::filesystem::is_directory(path, error)) {
      inputs.push_back(path);
      continue;
    }
    std::vector<std::filesystem::path> inside;
    for (const std::filesystem::directory_entry& entry : std::filesystem::directory_iterator(path, error)) {
      if (entry.is_regular_file(error)) {
        inside.push_back(entry.path());
      }
    }
    std::ranges::sort(inside);
    inputs.insert(inputs.end(), inside.begin(), inside.end());
  }
  return inputs;
}

}  // namespace

int main(int argc, char** argv) {
  const std::vector<std::filesystem::path> inputs = InputsNamedBy(argc, argv);
  if (inputs.empty()) {
    // Without this check, the test of a target whose directory is missing would
    // pass.
    std::fprintf(stderr, "no inputs: give the files, or a directory of them\n");
    return 2;
  }
  for (const std::filesystem::path& path : inputs) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
      std::fprintf(stderr, "%s: cannot be read\n", path.string().c_str());
      return 2;
    }
    const std::string bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    // The input is in memory of exactly its size, as the engine provides it, so
    // that AddressSanitizer reports a read past its end.
    const std::size_t size = bytes.size();
    const std::unique_ptr<std::uint8_t[]> data(new std::uint8_t[size]);
    std::ranges::copy(bytes, data.get());
    std::fprintf(stderr, "%s\n", path.string().c_str());
    (void)LLVMFuzzerTestOneInput(data.get(), size);
  }
  std::fprintf(stderr, "%zu inputs\n", inputs.size());
  return 0;
}
