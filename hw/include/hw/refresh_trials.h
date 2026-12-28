#pragma once

namespace bn::hw {

// The USB workload announces the profile to the host and accepts only
// the experiments enabled for this hardware. A null profile disables it.
struct RefreshTrials {
  const char* profile = nullptr;
  bool pressure = false;
  bool deferLayout = false;
};

RefreshTrials SystemRefreshTrials() noexcept;

// Responsiveness firmware only. The current refresh has sent its first frame.
bool FirstFrameSent() noexcept;

}  // namespace bn::hw
