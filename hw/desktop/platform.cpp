#include "hw/platform.h"

#include <chrono>

#include "desktop/device_profile.h"

namespace bn::hw {

namespace {

class DesktopClock final : public core::Clock {
 public:
  std::uint64_t NowUs() noexcept override {
    const auto elapsed = std::chrono::steady_clock::now() - start_;
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count());
  }

 private:
  std::chrono::steady_clock::time_point start_ = std::chrono::steady_clock::now();
};

}  // namespace

core::Clock& SystemClock() noexcept {
  static DesktopClock instance;
  return instance;
}

core::StartCause WhyStarted() noexcept { return core::StartCause::kPowerOn; }

const char* PortName() noexcept { return "desktop"; }

// The desktop simulates one device and draws its panel, so the two agree.
const char* DeviceFound() noexcept { return ChosenDevice().name; }

const char* DeviceBuiltFor() noexcept { return ChosenDevice().name; }

}  // namespace bn::hw
