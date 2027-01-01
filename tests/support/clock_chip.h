#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "parts/register_clock.h"

namespace bn::test {

// A clock chip on a bus, with `count` registers. A transfer that passes the
// last register continues at the first. The chip does not count time by itself.
class ClockChip final : public hw::RegisterPort {
 public:
  explicit ClockChip(std::size_t count) : count_(count) {}

  [[nodiscard]] bool Read(std::uint8_t reg, std::span<std::uint8_t> out) noexcept override {
    ++reads;
    if (silent || reads == failRead) {
      return false;
    }
    for (std::size_t i = 0; i < out.size(); ++i) {
      if (reg + i == count_ && reads == tickRead) {
        ++regs[0];
      }
      out[i] = regs[(reg + i) % count_];
    }
    return true;
  }

  [[nodiscard]] bool Write(std::uint8_t reg, std::span<const std::uint8_t> bytes) noexcept override {
    if (silent) {
      return false;
    }
    writes.push_back({.reg = reg, .bytes = {bytes.begin(), bytes.end()}});
    for (std::size_t i = 0; i < bytes.size() && keeps; ++i) {
      regs[(reg + i) % count_] = bytes[i];
    }
    return true;
  }

  struct Written {
    std::uint8_t reg = 0;
    std::vector<std::uint8_t> bytes;

    bool operator==(const Written&) const = default;
  };

  std::array<std::uint8_t, 256> regs{};
  std::vector<Written> writes;
  int reads = 0;
  int failRead = 0;     // The number of the read that fails, from 1, or 0 for none.
  bool silent = false;  // Whether every transfer fails.
  bool keeps = true;    // Whether the chip stores the bytes that it receives.
  // The number of the read, from 1, during which the clock advances by a second
  // when the transfer passes the last register, or 0 for none.
  int tickRead = 0;

 private:
  std::size_t count_;
};

}  // namespace bn::test
