#pragma once

#include <cstddef>
#include <cstdint>

// The Metalio's VCOM measurement (metalio4plus/panel.cpp). Take one
// reading in each second that the line floats. A conversion that has not
// finished by the next second fails the measurement: earlier readings
// cannot tell us where the voltage settled.

namespace bn::hw {

inline constexpr std::uint64_t kVcomFloatUs = 45'000'000;
inline constexpr std::uint64_t kVcomReadingEveryUs = 1'000'000;
inline constexpr std::uint64_t kVcomFirstReadingUs = 100'000;
inline constexpr std::size_t kVcomReadingCount = kVcomFloatUs / kVcomReadingEveryUs;

enum class VcomStep : std::uint8_t { kWait, kStart, kPoll, kComplete, kMissed };

// After each frame, given the time since VCOM began to float, the number
// of completed readings and whether a conversion is in progress.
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
