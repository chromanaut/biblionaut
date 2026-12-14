#include "core/light.h"

#include <algorithm>
#include <cstdint>

#include "desktop/device_profile.h"
#include "hw/platform.h"

namespace bn::hw {

namespace {

// The light of a simulated device that has one: it keeps the level it is set
// to, and lights nothing. The desktop runs everything on one thread.
class SimLight final : public core::Light {
 public:
  std::uint16_t Level() noexcept override { return level_; }
  void Set(std::uint16_t thousandths) noexcept override { level_ = std::min(thousandths, core::kLightWhole); }

 private:
  std::uint16_t level_ = 0;
};

}  // namespace

core::Light* SystemLight() noexcept {
  static SimLight instance;
  return ChosenDevice().light ? &instance : nullptr;
}

}  // namespace bn::hw
