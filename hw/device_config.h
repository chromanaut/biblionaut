#pragma once

#include <string_view>

#include "device_traits.h"
#include "hw/refresh_policy.h"
#include "hw/refresh_trials.h"

namespace bn::hw {

// The constants of one device, which its port selects at the start. The facts
// of the hardware (`traits`) are separate from the choices: the refresh policy
// and the workload's trials.
struct DeviceConfig {
  const char* name = "";  // The maker and the model (DeviceName()).
  DeviceTraits traits{};
  RefreshPolicy defaults{};
  RefreshTrials trials{};
};

// Returns the device that the firmware runs on or that the desktop simulates.
const DeviceConfig& SystemDevice() noexcept;
// Returns the device's refresh policy. If the device allows trials and `trial`
// names a known trial, returns the trial's policy.
RefreshPolicy RefreshFor(const DeviceConfig& device, std::string_view trial = {}) noexcept;

}  // namespace bn::hw
