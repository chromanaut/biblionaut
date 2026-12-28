#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace bn::hw::host {

// The desktop and host tools use these to read a whole binary file.
// An empty file succeeds. A failed read leaves the destination empty.
[[nodiscard]] bool ReadWholeFile(const std::string& path, std::string& contents);
[[nodiscard]] bool ReadWholeFile(const std::string& path, std::vector<std::uint8_t>& contents);

}  // namespace bn::hw::host
