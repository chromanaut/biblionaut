#pragma once

#include <cstdint>

// Decides when a board's input looks again for a touch controller that did not
// answer at the start. A controller answers only some time after it gets power
// or a reset: the Metalio E-Ink 4 Plus's took about 1.6 s. Without further
// looks, the device would have no touch until its next start.

namespace bn::hw {

class LookAgain {
 public:
  // The time between looks. Each look costs one short transfer for each address
  // that the controller can have.
  static constexpr std::uint64_t kEveryUs = 100'000;

  // Returns whether to look at `nowUs`: at the first call, and then every
  // kEveryUs.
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
