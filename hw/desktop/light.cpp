#include "core/light.h"

#include <algorithm>
#include <cstdint>

#include "desktop/device_profile.h"
#include "hw/platform.h"

namespace bn::hw {

namespace {

// The light of a simulated device that has one: it keeps the level it is set
// to, and lights nothing. It has one color, as the T5's has, the only device
// the desktop simulates with a light. The desktop runs everything on one
// thread.
class SimLight final : public core::Light {
 public:
  std::uint16_t Level() noexcept override { return level_; }
  void Set(std::uint16_t thousandths) noexcept override {
    level_ = std::min(thousandths, core::kLightWhole);
    if (level_ != 0) {
      lastOn_ = level_;
    }
  }
  std::uint16_t Toggle() noexcept override {
    level_ = level_ == 0 ? lastOn_ : 0;
    return level_;
  }
  void SetToggleLevel(std::uint16_t thousandths) noexcept override {
    if (thousandths != 0) {
      lastOn_ = std::min(thousandths, core::kLightWhole);
    }
  }
  bool HasWarmth() noexcept override { return false; }
  std::uint8_t Warmth() noexcept override { return 0; }
  void SetWarmth(std::uint8_t warmth) noexcept override { static_cast<void>(warmth); }

 private:
  std::uint16_t level_ = 0;
  std::uint16_t lastOn_ = core::kFirstLightLevel;
};

}  // namespace

core::Light* SystemLight() noexcept {
  static SimLight instance;
  return ChosenDevice().light ? &instance : nullptr;
}

}  // namespace bn::hw
