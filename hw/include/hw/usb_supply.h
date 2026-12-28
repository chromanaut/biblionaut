#pragma once

#include <cstdint>

// What a power port learns when it asks a part of its board whether USB
// power is present, and how it answers the loop from that.
//
// A question that failed says nothing about USB power. Taking it for the
// battery could put a device to sleep, or switch it off, while a computer or
// a charger is connected.

namespace bn::hw {

enum class Supply : std::uint8_t {
  kUnknown,  // The part did not answer, or its answer could not be read.
  kBattery,  // No USB power.
  kUsb,
};

// Keeps the last answer for a port that the loop asks at every turn
// (core::Power::ExternalPower()) and whose question costs a transfer or a
// measurement. `ask` puts the question to the part and returns a Supply.
//
// Not for use from two tasks at once.
class SupplyPoll {
 public:
  // How long an answer serves before Present() asks again.
  static constexpr std::int64_t kAskEveryUs = 250'000;

  // Whether USB power is present, as the last question that had an answer
  // found it: false until one has.
  template <typename Ask>
  [[nodiscard]] bool Present(std::int64_t nowUs, Ask ask) noexcept {
    if (!asked_ || nowUs - askedUs_ >= kAskEveryUs) {
      (void)AskNow(nowUs, ask);
    }
    return present_;
  }

  // Asks now, whenever the last question was, and returns the answer to this
  // question, which may be kUnknown.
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
