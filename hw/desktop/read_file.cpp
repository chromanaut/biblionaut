#include "hw/read_file.h"

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace bn::hw::host {

namespace {

// Size regular files up front so even a whole fonts image needs just one
// allocation and one read.
template <typename Buffer>
bool ReadInto(const std::string& path, Buffer& contents) {
  contents.clear();
  std::ifstream file(path, std::ios::binary);
  if (!file) {
    return false;
  }
  std::error_code error;
  const auto size = std::filesystem::file_size(path, error);
  if (!error && size != 0) {
    if (size > contents.max_size() || !std::in_range<std::streamsize>(size)) {
      return false;
    }
    const auto length = static_cast<std::size_t>(size);
    const auto read = [&](char* data, std::size_t bytes) noexcept {
      file.read(data, static_cast<std::streamsize>(bytes));
      return file ? bytes : std::size_t{0};
    };
    if constexpr (std::same_as<Buffer, std::string>) {
      contents.resize_and_overwrite(length, read);
    } else {
      contents.resize(length);
      // A stream reads bytes through a char pointer.
      read(reinterpret_cast<char*>(contents.data()), length);  // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast)
    }
    if (!file) {
      contents.clear();
      return false;
    }
  }
  // A pipe or a virtual file may have no reported size. Also keep bytes
  // appended to a regular file after the size check.
  if (file.peek() != std::ifstream::traits_type::eof()) {
    std::array<char, 16384> block;
    while (file.read(block.data(), static_cast<std::streamsize>(block.size())) || file.gcount() > 0) {
      contents.insert(contents.end(), block.begin(), block.begin() + file.gcount());
    }
  }
  if (file.bad() || !file.eof()) {
    contents.clear();
    return false;
  }
  return true;
}

}  // namespace

bool ReadWholeFile(const std::string& path, std::string& contents) { return ReadInto(path, contents); }

bool ReadWholeFile(const std::string& path, std::vector<std::uint8_t>& contents) { return ReadInto(path, contents); }

}  // namespace bn::hw::host
