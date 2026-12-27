#include "hw/platform.h"

#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <thread>

#include "core/haptics.h"
#include "desktop/device_profile.h"
#include "device_traits.h"
#include "hw/refresh_policy.h"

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

// The vibration motor of a simulated device that has one: it keeps whether
// the buzz is on, and buzzes nothing. Like a device's, it is on from the
// start. The desktop runs everything on one thread.
class SimHaptics final : public core::Haptics {
 public:
  bool On() noexcept override { return on_; }
  void SetOn(bool on) noexcept override { on_ = on; }

 private:
  bool on_ = true;
};

}  // namespace

core::Clock& SystemClock() noexcept {
  static DesktopClock instance;
  return instance;
}

core::StartCause WhyStarted() noexcept { return core::StartCause::kPowerOn; }

const char* StartDetail() noexcept { return ""; }

// The desktop saves nothing by waiting longer, and nothing here wakes the
// loop early, so every turn comes after the same short wait: 10 ms, or the
// number of milliseconds that BN_TURN_PAUSE_MS sets. A pause of zero runs
// the turns back to back, for a run that needs only the work done. A longer
// pause simulates a slower machine.
void WaitForTurn(bool /*idle*/) noexcept {
  static const long kPauseMs = [] {
    // NOLINTNEXTLINE(concurrency-mt-unsafe): read once; nothing sets the environment as the loop runs.
    const char* text = std::getenv("BN_TURN_PAUSE_MS");
    const long given = text != nullptr ? std::strtol(text, nullptr, 10) : 10;
    return given >= 0 ? given : 10;
  }();
  if (kPauseMs > 0) {
    std::this_thread::sleep_for(std::chrono::milliseconds(kPauseMs));
  }
}

bool KeepProcessorBusy(bool /*busy*/) noexcept { return true; }

const char* PortName() noexcept { return "desktop"; }

void BringUpBoard() noexcept {}

std::size_t HeapPsramBytes() noexcept { return ChosenDevice().heapPsramBytes; }

const DeviceTraits& SystemTraits() noexcept { return ChosenDevice().traits; }

RefreshTrials SystemRefreshTrials() noexcept { return SystemTraits().trials; }

bool HasButtonRow() noexcept { return SystemTraits().buttonRow; }

core::Haptics* SystemHaptics() noexcept {
  static SimHaptics instance;
  return ChosenDevice().haptics ? &instance : nullptr;
}

}  // namespace bn::hw
