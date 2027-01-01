#include "eegoreada4/lm3630a.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "core/light.h"

namespace bn::hw {
namespace {

// The registers, from TI's datasheet SNVS974B, section 7.6. The driver keeps
// the reset values for feedback, the voltage limit (24 V), and the switch
// current limit, and leaves the manufacturing test mode off.
constexpr std::uint8_t kControl = 0x00;
constexpr std::uint8_t kConfiguration = 0x01;
constexpr std::uint8_t kBoost = 0x02;
constexpr std::uint8_t kWarm = 0x03;
constexpr std::uint8_t kCool = 0x04;
constexpr std::uint8_t kCurrentA = 0x05;
constexpr std::uint8_t kCurrentB = 0x06;
constexpr std::uint8_t kOnOffRamp = 0x07;
constexpr std::uint8_t kRunRamp = 0x08;
constexpr std::uint8_t kInterrupt = 0x09;
constexpr std::uint8_t kFault = 0x0b;
constexpr std::uint8_t kRevision = 0x1f;
constexpr std::uint8_t kFilter = 0x50;

constexpr std::uint8_t kBoth = 0x06;
constexpr std::uint8_t kOvervoltage = 0x02;
constexpr std::uint8_t kOvercurrent = 0x04;
constexpr std::uint8_t kRamp = 0x09;  // 261 ms in either direction.

// Returns the code for `fraction` of the full brightness. It inverts the
// exponential curve in section 7.3.1.13. Each bank has a range of 5 mA, and
// full brightness is 1.5 mA for both banks together. Codes 1 to 3 are below the
// chip's minimum.
std::uint8_t Code(float fraction) noexcept {
  const float exponent = std::log(fraction * (1.5F / 5.0F)) / std::log(0.85F);
  const float code = (44.0F - exponent) * (256.0F / 44.0F) - 1.0F;
  return static_cast<std::uint8_t>(std::max(4L, std::lround(code)));
}

}  // namespace

Lm3630a::Codes Lm3630a::Mix(std::uint16_t thousandths, std::uint8_t warmth) noexcept {
  if (thousandths == 0) {
    return {};
  }
  const float level = static_cast<float>(std::min(thousandths, core::kLightWhole)) / core::kLightWhole;
  // The warm share is 10% to 90%, so that both banks stay lit: starting the
  // cool bank alone tripped the chip's protection. The split is of the current,
  // because the codes are not linear.
  const unsigned warm = 10U * core::kWarmthMost + 80U * std::min(warmth, core::kWarmthMost);
  constexpr unsigned kWhole = 100U * core::kWarmthMost;
  return {.warm = Code(level * static_cast<float>(warm) / kWhole),
          .cool = Code(level * static_cast<float>(kWhole - warm) / kWhole)};
}

bool Lm3630a::Matches(std::uint8_t reg, std::uint8_t value) noexcept {
  std::uint8_t got = 0;
  return port_.Read(reg, got) && got == value;
}

bool Lm3630a::Program(std::uint8_t reg, std::uint8_t value) noexcept {
  return port_.Write(reg, value) && Matches(reg, value);
}

bool Lm3630a::Reset() noexcept {
  if (!port_.Enable(true)) {
    return false;
  }
  port_.Wait(12);
  return Matches(kRevision, 2) && Matches(kControl, 0xc0) && Matches(kConfiguration, 0x18) && Matches(kBoost, 0x38) &&
         Matches(kWarm, 0) && Matches(kCool, 0) && Matches(kFault, 0);
}

bool Lm3630a::Probe() noexcept {
  const bool found = Reset();
  return port_.Enable(false) && found;
}

bool Lm3630a::Healthy() noexcept { return Matches(kInterrupt, 0) && Matches(kFault, 0); }

bool Lm3630a::StartupHealthy(std::uint8_t allowed) noexcept {
  // The interrupt status register records events since the last read (table
  // 13). This function accepts the events in `allowed` once, because an A4
  // reported them as the light started. After a repeated flag or a latched
  // fault, the caller cuts the power.
  std::uint8_t flags = 0;
  return port_.Read(kInterrupt, flags) && (flags & allowed) == flags && Matches(kFault, 0) && Healthy();
}

bool Lm3630a::Wake() noexcept {
  if (!Reset() || !Program(kFilter, 3) || !Program(kCurrentA, 0) || !Program(kCurrentB, 0) ||
      !Program(kOnOffRamp, kRamp) || !Program(kRunRamp, kRamp) || !Matches(kInterrupt, 0) ||
      !port_.Write(kControl, 0)) {
    return false;
  }
  // The chip clears its sleep status bit once it accepts brightness codes.
  for (unsigned attempt = 0; attempt < 20; ++attempt) {
    port_.Wait(1);
    std::uint8_t control = 0;
    if (!port_.Read(kControl, control)) {
      return false;
    }
    if (control == 0) {
      // The chip can record one overvoltage as it wakes with both outputs off.
      return StartupHealthy(kOvervoltage) && Matches(kBoost, 0x38) && Matches(kCurrentA, 0) && Matches(kCurrentB, 0);
    }
  }
  return false;
}

bool Lm3630a::Drive(Codes next) noexcept {
  const bool starting = active_ == Codes{};
  if (starting) {
    if (!Wake()) {
      return false;
    }
  } else if (!Healthy() || !Matches(kControl, kBoth)) {
    return false;
  }
  // Lower one bank's code before raising the other's. Both banks stay enabled,
  // so moving a slider never restarts the light.
  if (next.cool < active_.cool) {
    if (!Program(kCool, next.cool) || !Program(kWarm, next.warm)) {
      return false;
    }
  } else if (!Program(kWarm, next.warm) || !Program(kCool, next.cool)) {
    return false;
  }
  if (starting) {
    if (!Healthy() || !Program(kControl, kBoth)) {
      return false;
    }
    // The boost converter can cause one event as both banks start. This wait is
    // long enough for the dimmest setting, at which the event comes the latest.
    port_.Wait(35);
    if (!StartupHealthy(kOvervoltage | kOvercurrent) || !Matches(kControl, kBoth) || !Matches(kWarm, next.warm) ||
        !Matches(kCool, next.cool)) {
      return false;
    }
    port_.Wait(15);
  }
  return Healthy() && Matches(kControl, kBoth);
}

bool Lm3630a::Set(std::uint16_t thousandths, std::uint8_t warmth) noexcept {
  const Codes next = Mix(thousandths, warmth);
  if (next != Codes{} && Drive(next)) {
    active_ = next;
    return true;
  }
  active_ = {};
  return port_.Enable(false) && next == Codes{};
}

}  // namespace bn::hw
