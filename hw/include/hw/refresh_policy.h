#pragma once

#include <cstdint>
#include <string_view>

namespace bn::hw {

struct RefreshPolicy {
  std::uint64_t turnWaitUs = 0;
  bool fastBookSelection = false;
};

// One deadline for all queued presses. It allows time to lay out skipped
// pages and draw the destination after a fast black-and-white refresh.
inline constexpr std::uint64_t kTurnWaitUs = 200'000;

// DeviceFound() names either A4 "eegoreada4" on hardware. The simulator
// distinguishes the two models. Only panels with planes wait for a queued turn.
constexpr RefreshPolicy RefreshFor(std::string_view device, std::string_view trial = {}) noexcept {
  if (device == "t5" || device == "papers3") {
    return {.fastBookSelection = trial == "books" || trial == "both"};
  }
  if (device != "x4" && device != "x3" && device != "metalio4" && device != "eegoreada4" && device != "a4" &&
      device != "a4lite") {
    return {};
  }
  if (trial == "baseline" || trial == "books" || trial == "turns" || trial == "both") {
    return {.turnWaitUs = trial == "turns" || trial == "both" ? kTurnWaitUs : 0,
            .fastBookSelection = trial == "books" || trial == "both"};
  }
  return device == "x4" ? RefreshPolicy{.turnWaitUs = kTurnWaitUs, .fastBookSelection = true} : RefreshPolicy{};
}

// The panel and the reader use the same policy throughout a run.
RefreshPolicy SystemRefreshPolicy() noexcept;

}  // namespace bn::hw
