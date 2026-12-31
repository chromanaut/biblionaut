#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>

#include "core/input.h"

namespace bn::checks {

// One application task arms and consumes a short script. A separate timer
// task calls Sample, even while the application is in a long turn.
class TimedInput final : public core::Input {
 public:
  struct Step {
    std::uint32_t afterUs;
    core::Button button;
    core::InputEventKind kind;
  };
  static constexpr std::size_t kCapacity = 16;

  bool Start() noexcept override { return true; }
  [[nodiscard]] bool Pending() const noexcept override { return taken_ != ready_.load(); }
  bool Next(core::InputEvent& event) noexcept override;
  bool Idle() const noexcept;
  [[nodiscard]] bool Arm(std::uint64_t now, std::span<const Step> steps) noexcept;
  // True when the application should be woken to collect new events.
  [[nodiscard]] bool Sample(std::uint64_t now) noexcept;
  // Largest delay between a deadline and the timer actually running.
  std::uint32_t LateUs() const noexcept { return lateUs_.load(); }

 private:
  std::array<Step, kCapacity> steps_{};
  std::array<core::InputEvent, kCapacity> events_{};
  std::uint64_t start_ = 0;
  std::size_t count_ = 0;
  std::size_t taken_ = 0;
  std::atomic<std::size_t> ready_{0};
  std::atomic<bool> armed_{false};
  std::atomic<std::uint32_t> lateUs_{0};
};

}  // namespace bn::checks
