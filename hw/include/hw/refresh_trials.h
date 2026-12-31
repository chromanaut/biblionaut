#pragma once

namespace bn::hw {

// The USB workload announces the profile to the host and accepts only
// the experiments enabled for this hardware. A null profile disables it.
struct RefreshTrials {
  const char* profile = nullptr;
  bool pressure = false;
  bool policy = true;  // The workload may override the normal refresh policy.
  bool sleep = true;   // The test can restart over USB without a key press.
};

RefreshTrials SystemRefreshTrials() noexcept;

}  // namespace bn::hw
