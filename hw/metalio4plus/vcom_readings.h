#pragma once

#include <cstddef>
#include <cstdint>

// The timing of the VCOM measurement (metalio4plus/panel.cpp): one reading per
// second while VCOM floats. The measurement fails if a conversion has not
// finished by the next second, because the earlier readings cannot show where
// VCOM settled.

namespace bn::hw {

// How long VCOM floats. On the T5, it took about 22 s to settle. This board may
// have another capacitor on the line, so the firmware allows more.
inline constexpr std::uint64_t kVcomFloatUs = 45'000'000;
inline constexpr std::uint64_t kVcomReadingEveryUs = 1'000'000;
inline constexpr std::uint64_t kVcomFirstReadingUs = 100'000;
inline constexpr std::size_t kVcomReadingCount = kVcomFloatUs / kVcomReadingEveryUs;

enum class VcomStep : std::uint8_t { kWait, kStart, kPoll, kComplete, kMissed };

// Returns the next step of the measurement, after each frame: `floatedUs` is
// the time since VCOM began to float, `count` the number of completed readings,
// and `measuring` whether a conversion is in progress.
constexpr VcomStep NextVcomStep(std::uint64_t floatedUs, std::size_t count, bool measuring) noexcept {
  if (count == kVcomReadingCount) {
    return floatedUs >= kVcomFloatUs ? VcomStep::kComplete : VcomStep::kWait;
  }
  if (floatedUs >= (count + 1) * kVcomReadingEveryUs) {
    return VcomStep::kMissed;
  }
  if (measuring) {
    return VcomStep::kPoll;
  }
  const std::uint64_t due = count == 0 ? kVcomFirstReadingUs : count * kVcomReadingEveryUs;
  return floatedUs >= due ? VcomStep::kStart : VcomStep::kWait;
}

}  // namespace bn::hw
