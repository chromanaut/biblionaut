#pragma once

#include <filesystem>
#include <random>
#include <string>
#include <string_view>
#include <system_error>

namespace bn::test {

// Creates an empty folder among the computer's temporary files, named `prefix`
// followed by a random number. Returns an empty path if it cannot. Each test
// gets its own folder, because tests run in parallel and in more than one build
// at once.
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
