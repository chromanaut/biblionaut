#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <vector>

#include "core/byte_map.h"
#include "desktop/device_profile.h"
#include "hw/platform.h"

namespace bn::hw {

namespace {

// Returns the contents of the file that the first of BN_TEXT, BN_CONTROLS
// and BN_BOOK that is set names. Returns nothing if none names a file, or if
// the file cannot be read.
std::vector<std::uint8_t> ReadImage() {
  // NOLINTBEGIN(concurrency-mt-unsafe): read once, the first time the fonts are asked for.
  const char* path = std::getenv("BN_TEXT");
  if (path == nullptr) {
    path = std::getenv("BN_CONTROLS");
  }
  if (path == nullptr) {
    path = std::getenv("BN_BOOK");
  }
  // NOLINTEND(concurrency-mt-unsafe)
  if (path == nullptr) {
    return {};
  }
  std::ifstream file(path, std::ios::binary);
  if (!file) {
    return {};
  }
  return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

}  // namespace

core::ByteMap& SystemFonts() noexcept {
  static const std::vector<std::uint8_t> kImage = ReadImage();
  // Maps as much of the image at once as the simulated device has room for.
  static core::MemoryByteMap instance(kImage, kFontPageBytes, ChosenDevice().fontPages);
  return instance;
}

}  // namespace bn::hw
