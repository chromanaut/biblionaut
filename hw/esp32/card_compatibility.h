#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>

#include "core/checksum.h"

namespace bn::hw {

// The read-only check runs after card initialization and before registering
// the disk with FatFS. Only a bus shared with the panel needs it.
enum class CardCheck : std::uint8_t {
  kPassed,
  kBaselineFailed,
  kUnstable,
  kTransferFailed,
  kReadFailed,
  kChanged,
};

inline constexpr std::size_t kCardCheckBytes = 960;

template <class Read, class Send>
CardCheck CheckSharedCard(std::span<std::uint8_t, kCardCheckBytes> buffer, Read read, Send send) noexcept {
  const auto sector = buffer.first<512>();
  if (!read(sector)) {
    return CardCheck::kBaselineFailed;
  }
  const auto expected = core::Crc32(sector);
  if (!read(sector)) {
    return CardCheck::kBaselineFailed;
  }
  if (core::Crc32(sector) != expected) {
    return CardCheck::kUnstable;
  }

  // The eight bytes and their position in an otherwise white strip reproduce
  // the timeout with both selects high. Never send the contents of sector 0.
  constexpr std::array<std::uint8_t, 8> kPixels = {0xFD, 0xFF, 0xF9, 0xF0, 0x01, 0xE0, 0x01, 0xE3};
  std::ranges::fill(buffer, 0xFF);
  std::ranges::copy(kPixels, buffer.begin() + 151);
  if (!send(std::span<const std::uint8_t>(buffer))) {
    return CardCheck::kTransferFailed;
  }
  if (!read(sector)) {
    return CardCheck::kReadFailed;
  }
  return core::Crc32(sector) == expected ? CardCheck::kPassed : CardCheck::kChanged;
}

// FatFS serializes transactions on this volume. A read timeout or CRC
// failure followed by a successful status command is the failure seen on
// shared buses. A removed card fails the status check too.
class CardGuard {
 public:
  bool Blocked() const noexcept { return blocked_.load(); }
  void Block() noexcept { blocked_.store(true); }

  void ReadResult(bool suspect) noexcept { checkStatus_ = suspect; }
  void StatusResult(bool responded) noexcept {
    if (checkStatus_ && responded) {
      Block();
    }
    checkStatus_ = false;
  }

 private:
  std::atomic<bool> blocked_{false};
  bool checkStatus_ = false;
};

}  // namespace bn::hw
