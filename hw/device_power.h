#pragma once

#include "core/power.h"

namespace bn::hw {

// The base class of each port's core::Power, including the desktop's. It
// returns the behavior of the power key from the device's traits. The port
// decides whether the device can sleep or switch off.
class DevicePower : public core::Power {
 public:
  [[nodiscard]] core::PowerControls Controls() const noexcept final;

 protected:
  ~DevicePower() = default;
};

}  // namespace bn::hw
