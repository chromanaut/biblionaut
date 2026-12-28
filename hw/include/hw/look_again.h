#pragma once

#include <cstdint>

// When a board's input looks again for a touch controller that did not answer
// as the firmware started. A controller answers only some time after it gets
// its power or a reset: the Metalio E-Ink 4 Plus's took 1.58 s after a reset.
// The timer that reads the input looks for it until it answers, so a slow
// controller does not leave the device without touch until its next start.

namespace bn::hw {

class LookAgain {
 public:
  // A look at a part that does not answer costs one short transfer for each
  // address at which it could be.
  static constexpr std::uint64_t kEveryUs = 100'000;

  // Whether to look at `nowUs`: at the first call, and then at the first call
  // after each kEveryUs.
  [[nodiscard]] bool Due(std::uint64_t nowUs) noexcept {
    if (nowUs < nextUs_) {
      return false;
    }
    nextUs_ = nowUs + kEveryUs;
    return true;
  }

 private:
  std::uint64_t nextUs_ = 0;
};

}  // namespace bn::hw
