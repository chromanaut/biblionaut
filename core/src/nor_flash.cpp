#include "core/nor_flash.h"

#include <algorithm>

namespace bn::core {

bool MemoryNorFlash::Write(std::size_t at, std::span<const std::uint8_t> bytes) noexcept {
  if (off_ || at > bytes_.size() || bytes.size() > bytes_.size() - at) {
    return false;
  }
  const std::span<std::uint8_t> into = bytes_.subspan(at, bytes.size());
  // A device cannot store a byte that has a 1 where the flash has a 0.
  for (std::size_t i = 0; i < bytes.size(); ++i) {
    if ((into[i] & bytes[i]) != bytes[i]) {
      ++refused_;
      return false;
    }
  }
  ++writes_;
  if (!cut_ || bytes.size() <= untilCut_) {
    std::ranges::copy(bytes, into.begin());
    bytesWritten_ += bytes.size();
    untilCut_ -= cut_ ? bytes.size() : 0;
    return true;
  }
  // The power fails inside this write.
  std::ranges::copy(bytes.first(untilCut_), into.begin());
  const std::uint8_t torn = bytes[untilCut_] | unwritten_;
  into[untilCut_] = static_cast<std::uint8_t>(into[untilCut_] & torn);
  bytesWritten_ += untilCut_;
  untilCut_ = 0;
  off_ = true;
  return false;
}

bool MemoryNorFlash::Erase(std::size_t sector) noexcept {
  if (off_ || sector >= bytes_.size() / kSectorBytes) {
    return false;
  }
  constexpr std::uint8_t kErased = 0xFF;
  std::ranges::fill(bytes_.subspan(sector * kSectorBytes, kSectorBytes), kErased);
  ++erases_;
  return true;
}

}  // namespace bn::core
