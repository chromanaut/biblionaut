#include "hw/platform.h"

#include <chrono>
#include <thread>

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

// The desktop has nothing to save by waiting longer, and nothing here wakes
// the loop early: every turn comes after the same short wait.
void WaitForTurn(bool /*idle*/) noexcept { std::this_thread::sleep_for(std::chrono::milliseconds(10)); }

const char* PortName() noexcept { return "desktop"; }

// The desktop simulates one device and draws its panel, so the two agree.
const char* DeviceFound() noexcept { return ChosenDevice().name; }

}  // namespace bn::hw
