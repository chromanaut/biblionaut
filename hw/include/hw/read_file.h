#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace bn::hw::host {

// Reads a whole binary file, for the desktop application and the host tools. If
// a read fails, returns false and leaves `contents` empty. An empty file is not
// a failure.
[[nodiscard]] bool ReadWholeFile(const std::string& path, std::string& contents);
[[nodiscard]] bool ReadWholeFile(const std::string& path, std::vector<std::uint8_t>& contents);

}  // namespace bn::hw::host
