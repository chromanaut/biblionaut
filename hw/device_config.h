#pragma once

#include <string_view>

#include "device_traits.h"
#include "hw/refresh_policy.h"
#include "hw/refresh_trials.h"

namespace bn::hw {

// A port selects all of this together. Changing the defaults or enabling a
// workload experiment leaves the hardware description alone.
struct DeviceConfig {
  const char* name = "";  // The maker and the model (DeviceName()).
  DeviceTraits traits{};
  RefreshPolicy defaults{};
  RefreshTrials trials{};
};

const DeviceConfig& SystemDevice() noexcept;
RefreshPolicy RefreshFor(const DeviceConfig& device, std::string_view trial = {}) noexcept;

}  // namespace bn::hw
