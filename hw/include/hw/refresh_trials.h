#pragma once

namespace bn::hw {

// The USB workload announces the profile to the host and accepts only
// the experiments enabled for this hardware. A null profile disables it.
struct RefreshTrials {
  const char* profile = nullptr;
  bool pressure = false;
};

RefreshTrials SystemRefreshTrials() noexcept;

}  // namespace bn::hw
