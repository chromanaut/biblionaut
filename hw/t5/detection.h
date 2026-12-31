#pragma once

#include <array>
#include <cstdint>

#include "t5/expander_start.h"

namespace bn::hw::t5 {

inline constexpr std::uint8_t kExpander = 0x20;
inline constexpr std::uint8_t kGauge = 0x55;
inline constexpr std::uint8_t kGaugeVoltage = 0x08;
inline constexpr std::uint8_t kGaugeCharge = 0x2C;
inline constexpr std::uint8_t kCharger = 0x6B;
inline constexpr std::uint8_t kChargerPart = 0x14;

// Keep the evidence from the failed pass. Reading these registers again
// to explain a failure could give different answers.
struct Reading {
  int status = 0;
  unsigned value = 0;
};

struct Detection {
  unsigned failedPass = 0;
  Reading expander;
  Reading millivolts;
  Reading percent;
  Reading charger;
};

// A successful read returns zero. The expander must answer both times,
// each time alongside a plausible gauge reading or the BQ25896 part ID.
template <typename Read, typename Wait>
Detection Detect(Read read, Wait wait) noexcept {
  const auto sample = [&](std::uint8_t address, std::uint8_t reg, unsigned count) {
    std::array<std::uint8_t, 2> bytes{};
    const int status = read(address, reg, bytes.data(), count);
    return Reading{status, unsigned{bytes[0]} | (unsigned{bytes[1]} << 8U)};
  };
  const auto probe = [&](Detection& result) {
    result.expander = sample(kExpander, kExpanderConfig0, 2);
    if (result.expander.status != 0) {
      return false;
    }
    result.millivolts = sample(kGauge, kGaugeVoltage, 2);
    if (result.millivolts.status == 0 && result.millivolts.value >= 2500 && result.millivolts.value <= 4500) {
      return true;
    }
    result.percent = sample(kGauge, kGaugeCharge, 2);
    if (result.percent.status == 0 && result.percent.value <= 100) {
      return true;
    }
    result.charger = sample(kCharger, kChargerPart, 1);
    return result.charger.status == 0 && (result.charger.value & 0x38U) == 0;
  };

  Detection result;
  const bool first = probe(result);
  wait();
  if (!first) {
    result.failedPass = 1;
  } else if (!probe(result)) {
    result.failedPass = 2;
  }
  return result;
}

}  // namespace bn::hw::t5
