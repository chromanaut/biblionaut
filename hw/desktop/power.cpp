#include <cstdint>
#include <cstdlib>

#include "desktop/sim_power.h"
#include "hw/platform.h"

namespace bn::hw {

bool SimPower::Start() noexcept {
  // NOLINTNEXTLINE(concurrency-mt-unsafe): read once, by the one thread that asks about power.
  if (const char* text = std::getenv("BN_BATTERY_MV"); text != nullptr) {
    char* end = nullptr;
    const long value = std::strtol(text, &end, 10);
    if (end != text && *end == '\0' && value >= 0 && value <= UINT16_MAX) {
      millivolts_ = static_cast<std::uint16_t>(value);
    }
  }
  // NOLINTNEXTLINE(concurrency-mt-unsafe): as above.
  onBattery_ = std::getenv("BN_ON_BATTERY") != nullptr;
  return true;
}

core::BatteryReading SimPower::Battery() noexcept {
  return {.ok = true, .calibrated = true, .millivolts = millivolts_, .least = millivolts_, .most = millivolts_};
}

void SimPower::SwitchOff() noexcept {
  // What is still buffered for the files this program writes goes out as
  // it ends.
  // NOLINTNEXTLINE(concurrency-mt-unsafe): the program has one thread.
  std::exit(0);
}

SimPower& SystemSimPower() noexcept {
  static SimPower instance;
  return instance;
}

core::Power& SystemPower() noexcept { return SystemSimPower(); }

}  // namespace bn::hw
