#pragma once

#include "core/power.h"

namespace bn::hw {

// All hardware ports, including the simulator, describe the key the same
// way. The port still decides whether it can sleep or switch off right now.
class DevicePower : public core::Power {
 public:
  [[nodiscard]] core::PowerControls Controls() const noexcept final;

 protected:
  ~DevicePower() = default;
};

}  // namespace bn::hw
