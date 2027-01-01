#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>

#include "core/input.h"

namespace bn::checks {

// Sends a script of button events at set times, so that a check can press
// buttons by itself.
//
// The application's task calls Arm(), Next(), Pending(), and Idle(). A timer
// task calls Sample(), which adds the events that are due, even during a long
// turn of the application. No other task may use the object at the same time.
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
  // Returns whether the application has read every event of the last script.
  bool Idle() const noexcept;
  // Starts a script, whose times count from `now`. Returns false if the last
  // script is not over (Idle()), or if `steps` is empty, longer than kCapacity,
  // or not in the order of the times.
  [[nodiscard]] bool Arm(std::uint64_t now, std::span<const Step> steps) noexcept;
  // Adds the events that are due at `now`. Returns true if it added any, so
  // that the caller can wake the application.
  [[nodiscard]] bool Sample(std::uint64_t now) noexcept;
  // The longest time between the moment when an event was due and the call of
  // Sample() that added it.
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
