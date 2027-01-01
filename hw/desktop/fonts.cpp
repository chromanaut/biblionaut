#include <cstdint>
#include <cstdlib>
#include <vector>

#include "core/byte_map.h"
#include "desktop/device_profile.h"
#include "hw/platform.h"
#include "hw/read_file.h"

namespace bn::hw {

namespace {

// Returns the contents of the fonts image that BN_CONTROLS names, or BN_BOOK if
// BN_CONTROLS is not set. Returns an empty vector if neither is set or the file
// cannot be read.
std::vector<std::uint8_t> ReadImage() {
  // NOLINTBEGIN(concurrency-mt-unsafe): the program reads them once, at the first request for the fonts.
  const char* path = std::getenv("BN_CONTROLS");
  if (path == nullptr) {
    path = std::getenv("BN_BOOK");
  }
  // NOLINTEND(concurrency-mt-unsafe)
  if (path == nullptr) {
    return {};
  }
  std::vector<std::uint8_t> image;
  if (!host::ReadWholeFile(path, image)) {
    return {};
  }
  return image;
}

}  // namespace

core::ByteMap& SystemFonts() noexcept {
  static const std::vector<std::uint8_t> kImage = ReadImage();
  // Maps at once only as many pages of the image as the simulated device can.
  static core::MemoryByteMap instance(kImage, kFontPageBytes, ChosenDevice().fontPages);
  return instance;
}

}  // namespace bn::hw
