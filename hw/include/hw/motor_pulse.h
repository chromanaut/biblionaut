#pragma once

#include <atomic>
#include <cstdint>

#include "core/haptics.h"

// The buzz of a vibration motor that a board switches on and off, timed by
// the readings of the board's input (core/haptics.h). The inputs of the two
// Metalio boards start a buzz when a finger lands on a control, and end it
// at the first reading after the buzz has lasted its length
// (metalio4plus/input.cpp, metalio4/input.cpp).
//
// A motor that is left running drains the battery, so once a buzz has begun
// the pulse switches the motor off at each reading until a write that does so
// succeeds. A write that fails to switch the motor on may still have reached
// the line, so it also leads to switching the motor off.
//
// Before polling begins, Stop() switches off a motor that a restart may
// have left running. The input's timer then calls Touch() and Tick(),
// which drive the motor. Once the timer has stopped for good, as before a
// sleep, Stop() ends a buzz under way. Any task may call On() and SetOn(),
// which read and write only an atomic. `drive` switches the motor on (true)
// or off (false) and returns false if the write failed.
//
// Its tests turn the buzz on and off from one thread while another touches
// and reads, under ThreadSanitizer (docs/checks.md).

namespace bn::hw {

class MotorPulse {
 public:
  // `lengthUs` is how long a buzz lasts, at the least.
  explicit constexpr MotorPulse(std::uint64_t lengthUs) noexcept : lengthUs_(lengthUs) {}

  // Whether a touch buzzes the motor: it does until SetOn(false).
  [[nodiscard]] bool On() const noexcept { return on_.load(std::memory_order_relaxed); }
  void SetOn(bool on) noexcept { on_.store(on, std::memory_order_relaxed); }

  // Switch the motor off even if its state is unknown, as at startup.
  // On failure Tick() keeps trying, even when the reader disabled the buzz.
  template <typename Drive>
  void Stop(Drive drive) noexcept {
    state_ = drive(false) ? State::kOff : State::kStopping;
  }

  // A finger has landed on a control at `nowUs`. If the buzz is on, switches
  // the motor on and starts timing the buzz. If the motor already runs, the
  // buzz lasts its length from `nowUs` instead, with no write.
  template <typename Drive>
  void Touch(std::uint64_t nowUs, Drive drive) noexcept {
    if (!On() || state_ == State::kStopping) {
      return;
    }
    startedUs_ = nowUs;
    if (state_ == State::kOff) {
      state_ = drive(true) ? State::kRunning : State::kStopping;
    }
  }

  // A reading at `nowUs`. Switches the motor off once the buzz has lasted its
  // length, and again at each call until a write that does so succeeds.
  template <typename Drive>
  void Tick(std::uint64_t nowUs, Drive drive) noexcept {
    if (state_ == State::kOff || (state_ == State::kRunning && nowUs - startedUs_ < lengthUs_)) {
      return;
    }
    Stop(drive);
  }

  // Whether the motor may be running: a buzz is under way, or the write that
  // ends one has not yet succeeded. For the input's task only.
  [[nodiscard]] bool Running() const noexcept { return state_ != State::kOff; }

 private:
  enum class State : std::uint8_t {
    kOff,
    kRunning,   // Switched on at startedUs_.
    kStopping,  // To be switched off: a write failed.
  };

  std::uint64_t lengthUs_;
  std::atomic<bool> on_{true};
  // Only the input's task reads and writes these.
  State state_ = State::kOff;
  std::uint64_t startedUs_ = 0;
};

// The application's switch for a board's buzz: it turns `pulse` on and off,
// from any task. `pulse` must outlive it.
class MotorPulseSwitch final : public core::Haptics {
 public:
  explicit constexpr MotorPulseSwitch(MotorPulse& pulse) noexcept : pulse_(pulse) {}

  bool On() noexcept override { return pulse_.On(); }
  void SetOn(bool on) noexcept override { pulse_.SetOn(on); }

 private:
  MotorPulse& pulse_;
};

}  // namespace bn::hw
