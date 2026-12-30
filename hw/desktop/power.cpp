#include <cstdint>
#include <cstdlib>

#include "desktop/sim_power.h"
#include "hw/platform.h"

namespace bn::hw {

namespace {

// The charge that the stand-in's gauge counts as remaining in its battery,
// and as a full battery's.
constexpr std::uint16_t kSimRemainingMah = 1000;
constexpr std::uint16_t kSimFullMah = 2000;
constexpr std::uint16_t kSimPercent = 50;

// The stand-in's battery: made up, not measured, with the capacity that its
// gauge counts a full battery as holding.
constexpr core::BatteryModel kSimBattery = {
    .capacityMah = kSimFullMah,
    .millivoltsAtTenths = {3400, 3470, 3540, 3610, 3680, 3750, 3820, 3890, 3960, 4030, 4100},
};

}  // namespace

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
  if (const char* text = std::getenv("BN_BATTERY_MA"); text != nullptr) {
    char* end = nullptr;
    const long value = std::strtol(text, &end, 10);
    if (end != text && *end == '\0' && value >= INT16_MIN && value <= INT16_MAX) {
      current_ = {.ok = true,
                  .milliamps = static_cast<std::int16_t>(value),
                  .remainingMah = kSimRemainingMah,
                  .fullMah = kSimFullMah,
                  .percent = kSimPercent};
    }
  }
  // NOLINTNEXTLINE(concurrency-mt-unsafe): as above.
  onBattery_ = std::getenv("BN_ON_BATTERY") != nullptr;
  return true;
}

const core::BatteryModel* SimPower::Model() noexcept { return &kSimBattery; }

std::uint16_t SimPower::SwitchOffUnderMv() noexcept { return kSimBattery.millivoltsAtTenths.front(); }

core::BatteryReading SimPower::Battery() noexcept {
  return {.ok = true, .calibrated = true, .millivolts = millivolts_, .least = millivolts_, .most = millivolts_};
}

void SimPower::SwitchOff() noexcept {
  // Exiting flushes the data still buffered for the files that this program
  // writes.
  // NOLINTNEXTLINE(concurrency-mt-unsafe): only the main thread exits and the worker joins at exit.
  std::exit(0);
}

SimPower& SystemSimPower() noexcept {
  static SimPower instance;
  return instance;
}

core::Power& SystemPower() noexcept { return SystemSimPower(); }

}  // namespace bn::hw
