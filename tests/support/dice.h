#pragma once

#include <cstdint>

namespace bn::test {

// Generates the same numbers on every machine, which the standard library's
// distributions do not guarantee.
class Dice {
 public:
  explicit Dice(std::uint32_t seed) : state_(seed) {}

  // Returns the next number, of 24 bits.
  std::uint32_t Next() {
    state_ = (state_ * 1664525U) + 1013904223U;
    return state_ >> 8U;
  }
  // Returns a number from 0 up to, and not including, `below`.
  std::uint32_t Below(std::uint32_t below) { return Next() % below; }
  // Returns a number from `low` up to, and including, `high`.
  std::uint32_t Between(std::uint32_t low, std::uint32_t high) { return low + Below(high - low + 1); }
  // Returns true for one call in `n`, on average.
  bool OneIn(std::uint32_t n) { return Below(n) == 0; }

 private:
  std::uint32_t state_;
};

}  // namespace bn::test
