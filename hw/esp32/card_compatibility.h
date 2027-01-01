#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>

#include "core/checksum.h"

namespace bn::hw {

// The result of CheckSharedCard(). docs/storage.md explains the check (Cards
// sharing the display bus).
enum class CardCheck : std::uint8_t {
  kPassed,
  kBaselineFailed,
  kUnstable,
  kTransferFailed,
  kReadFailed,
  kChanged,
};

inline constexpr std::size_t kCardCheckBytes = 960;

// Checks that the card still returns sector 0 correctly after a strip of pixels
// passes on the bus. Only a card that shares its bus with the panel needs the
// check, which runs after the card's initialization and before FatFS gets the
// disk. `read` reads sector 0, and `send` sends the strip with both select
// lines high. The check writes nothing to the card.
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

  // These eight bytes, at this position in an otherwise white strip, make the
  // next read of an incompatible card time out, although both select lines are
  // high. Never send the contents of sector 0.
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

// Blocks the card after the failure seen on shared buses: a read that times out
// or has a CRC error, followed by a status command that succeeds. If someone
// removed the card, the status command fails too, and the card is not blocked.
//
// FatFS serializes the commands, so only blocked_ needs to be atomic.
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
