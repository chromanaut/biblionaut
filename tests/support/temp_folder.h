#pragma once

#include <cstdint>
#include <filesystem>
#include <random>
#include <string>
#include <string_view>
#include <system_error>

namespace bn::test {

// A new, empty folder of the test's own among the computer's temporary
// files, named `prefix` and a random number, as mkdtemp makes one on the
// systems that have it; or an empty path if none could be made. Tests run
// side by side, and in more than one build at once, so no two share one.
inline std::filesystem::path MakeTempFolder(std::string_view prefix) {
  std::random_device seed;
  std::mt19937_64 numbers(seed());
  const std::filesystem::path base = std::filesystem::temp_directory_path();
  for (int attempt = 0; attempt < 100; ++attempt) {
    std::filesystem::path folder = base / (std::string(prefix) + std::to_string(numbers()));
    std::error_code error;
    if (std::filesystem::create_directory(folder, error) && !error) {
      return folder;
    }
  }
  return {};
}

}  // namespace bn::test
