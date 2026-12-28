#pragma once

#include <cstdint>

namespace bn::hw {

struct RefreshPolicy {
  std::uint64_t turnWaitUs = 0;
  bool fastBookSelection = false;
  // Whether a fast refresh shows a page turned into another chapter. Every trial
  // leaves it out.
  bool fastChapters = false;
  // Whether a half refresh shows the first page after a run that ended in order
  // (core::EndedInOrder()), in place of a full one. No trial changes it.
  bool halfAtStart = false;
};

// One deadline for all queued presses. It allows time to lay out skipped
// pages and draw the destination after a fast black-and-white refresh.
inline constexpr std::uint64_t kTurnWaitUs = 200'000;

// The USB workload announces the profile to the host and accepts only
// the experiments enabled for this hardware. A null profile disables it.
struct RefreshTrials {
  const char* profile = nullptr;
  bool pressure = false;
  bool deferLayout = false;
};

RefreshTrials SystemRefreshTrials() noexcept;

// The panel and the reader use the same policy throughout a run.
RefreshPolicy SystemRefreshPolicy() noexcept;

// Responsiveness firmware only. The current refresh has sent its first frame.
bool FirstFrameSent() noexcept;

}  // namespace bn::hw
