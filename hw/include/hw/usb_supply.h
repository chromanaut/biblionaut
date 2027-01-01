#pragma once

#include <cstdint>

// Remembers whether USB power is present, for a power port that must query a
// part of its board to find out. A failed query leaves the last answer
// unchanged. If it counted as "battery", the device could sleep or switch off
// while it is connected to a computer or a charger.

namespace bn::hw {

enum class Supply : std::uint8_t {
  kUnknown,  // The part gave no usable answer.
  kBattery,  // No USB power.
  kUsb,
};

// Limits how often the port queries the part. The loop calls
// core::Power::ExternalPower() at every turn, but a query costs a transfer or a
// measurement. `ask` queries the part and returns a Supply. One task uses this
// at a time.
class SupplyPoll {
 public:
  // How long Present() uses an answer before it queries the part again.
  static constexpr std::int64_t kAskEveryUs = 250'000;

  // Returns whether USB power is present, by the last usable answer. Returns
  // false until there is a usable answer.
  template <typename Ask>
  [[nodiscard]] bool Present(std::int64_t nowUs, Ask ask) noexcept {
    if (!asked_ || nowUs - askedUs_ >= kAskEveryUs) {
      (void)AskNow(nowUs, ask);
    }
    return present_;
  }

  // Queries the part now, and returns its answer, which may be kUnknown.
  template <typename Ask>
  [[nodiscard]] Supply AskNow(std::int64_t nowUs, Ask ask) noexcept {
    asked_ = true;
    askedUs_ = nowUs;
    const Supply supply = ask();
    if (supply != Supply::kUnknown) {
      present_ = supply == Supply::kUsb;
    }
    return supply;
  }

 private:
  bool asked_ = false;
  bool present_ = false;
  std::int64_t askedUs_ = 0;
};

}  // namespace bn::hw
