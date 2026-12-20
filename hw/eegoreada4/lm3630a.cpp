#include "eegoreada4/lm3630a.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "core/light.h"

namespace bn::hw {
namespace {

// TI LM3630A, SNVS974B, section 7.6. Keep the reset values for feedback,
// the voltage limit (24 V) and the switch current limit.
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

// Invert the exponential curve in section 7.3.1.13. Each bank has a 5 mA
// range. The two together get at most 1.5 mA nominal. Codes 1 to 3 are
// below the driver's minimum.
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
  // Keep both strings lit even at the ends. Starting the cool bank alone
  // tripped the driver's protection. Split the current before encoding it.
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
  // Interrupt status records events since the last read (TI table 13).
  // Only tolerate the observed startup events once. A recurring flag or
  // a latched fault must cut power. Leave manufacturing test mode off.
  std::uint8_t flags = 0;
  return port_.Read(kInterrupt, flags) && (flags & allowed) == flags && Matches(kFault, 0) && Healthy();
}

bool Lm3630a::Wake() noexcept {
  if (!Reset() || !Program(kFilter, 3) || !Program(kCurrentA, 0) || !Program(kCurrentB, 0) ||
      !Program(kOnOffRamp, kRamp) || !Program(kRunRamp, kRamp) || !Matches(kInterrupt, 0) ||
      !port_.Write(kControl, 0)) {
    return false;
  }
  // The sleep status bit clears once the chip can accept brightness writes.
  for (unsigned attempt = 0; attempt < 20; ++attempt) {
    port_.Wait(1);
    std::uint8_t control = 0;
    if (!port_.Read(kControl, control)) {
      return false;
    }
    if (control == 0) {
      // Waking with both outputs off can log a single overvoltage event.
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
  // Reduce the outgoing color first. Leave both banks enabled throughout
  // a change, so a slider adjustment never restarts the light.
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
    // The boost converter can log a brief event as both strings turn on.
    // Check again after settling, with no exceptions for later events.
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
