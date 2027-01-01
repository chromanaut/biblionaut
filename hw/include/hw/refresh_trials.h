#pragma once

namespace bn::hw {

// The parts of the responsiveness workload that this device supports
// (docs/x4-responsiveness.md). A computer starts the workload over USB, and the
// workload sends `profile` to the computer. Without a profile, the device runs
// no workload.
struct RefreshTrials {
  const char* profile = nullptr;
  bool pressure = false;  // Whether the workload may fill the heap with small blocks.
  bool policy = true;     // Whether a build may replace the device's refresh policy (BN_REFRESH_TRIAL).
  bool sleep = true;      // Whether the workload may test sleep, which needs a device that USB can wake.
};

RefreshTrials SystemRefreshTrials() noexcept;

}  // namespace bn::hw
