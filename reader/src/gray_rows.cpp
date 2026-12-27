#include "reader/gray_rows.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

namespace bn::reader {

namespace {

constexpr std::uint32_t kFourWhite = 0xFFFFFFFFU;

// Four pixels' grays as one number: kFourWhite if all are white, zero if all
// are black, whichever end of the number holds the first pixel.
std::uint32_t Four(std::span<const std::uint8_t> grays) noexcept {
  std::uint32_t four = 0;
  std::memcpy(&four, grays.data(), sizeof four);
  return four;
}

}  // namespace

void PackLevels(std::span<const std::uint8_t> grays, unsigned bits, unsigned top,
                std::span<std::uint8_t> kept) noexcept {
  if (bits == 0 || bits > 8) {
    return;
  }
  // The pixels a byte holds.
  const std::size_t each = 8 / bits;
  const std::size_t width = std::min(grays.size(), kept.size() * each);
  const std::size_t whole = width / each;
  const std::uint8_t white = KeptWhite(bits, top);
  for (std::size_t at = 0; at < whole; ++at) {
    const std::span<const std::uint8_t> group = grays.subspan(at * each, each);
    if (each >= 4) {
      std::uint32_t all = Four(group);
      std::uint32_t any = all;
      if (each == 8) {
        const std::uint32_t second = Four(group.subspan(4));
        all &= second;
        any |= second;
      }
      if (all == kFourWhite) {
        kept[at] = white;
        continue;
      }
      if (any == 0) {
        kept[at] = 0;
        continue;
      }
    }
    unsigned byte = 0;
    for (std::size_t pixel = 0; pixel < each; ++pixel) {
      byte |= LevelOf(group[pixel], top) << (8U - bits - (pixel * bits));
    }
    kept[at] = static_cast<std::uint8_t>(byte);
  }
  if (whole < kept.size()) {
    // The pixels left over, fewer than a byte holds, and clear bits after them.
    unsigned byte = 0;
    for (std::size_t x = whole * each; x < width; ++x) {
      byte |= LevelOf(grays[x], top) << (8U - bits - ((x - (whole * each)) * bits));
    }
    kept[whole] = static_cast<std::uint8_t>(byte);
    std::fill(kept.begin() + static_cast<std::ptrdiff_t>(whole) + 1, kept.end(), std::uint8_t{0});
  }
}

}  // namespace bn::reader
