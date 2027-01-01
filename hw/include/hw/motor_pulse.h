#pragma once

#include <atomic>
#include <cstdint>

#include "core/haptics.h"

// Times the buzz of a vibration motor that a board switches on and off. The
// input of each Metalio board starts a buzz when a finger lands, and ends it at
// a later reading (core/haptics.h).
//
// A motor that keeps running drains the battery. So after a failed write,
// either to start or to stop the motor, Tick() writes the stop again at each
// reading until it succeeds.
//
// Call Stop() before the readings begin, because a restart may have left the
// motor running, and after they end, such as before sleep. In between, only the
// task that reads the input may call Touch() and Tick(). Any task may call On()
// and SetOn(), which use only an atomic. `drive` switches the motor on (true)
// or off (false), and returns false if the write failed. thread_tests calls
// both groups from two threads (docs/checks.md).

namespace bn::hw {

class MotorPulse {
 public:
  // `lengthUs` is the minimum length of a buzz.
  explicit constexpr MotorPulse(std::uint64_t lengthUs) noexcept : lengthUs_(lengthUs) {}

  // Returns whether a touch starts a buzz. True until SetOn(false).
  [[nodiscard]] bool On() const noexcept { return on_.load(std::memory_order_relaxed); }
  void SetOn(bool on) noexcept { on_.store(on, std::memory_order_relaxed); }

  // Switches the motor off, even if its state is unknown. If the write fails,
  // Tick() tries again, even after SetOn(false).
  template <typename Drive>
  void Stop(Drive drive) noexcept {
    state_ = drive(false) ? State::kOff : State::kStopping;
  }

  // Starts a buzz at `nowUs`, if On(). If the motor already runs, the buzz
  // lasts its full length from `nowUs`.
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

  // Ends the buzz after its length. Call it at every reading.
  template <typename Drive>
  void Tick(std::uint64_t nowUs, Drive drive) noexcept {
    if (state_ == State::kOff || (state_ == State::kRunning && nowUs - startedUs_ < lengthUs_)) {
      return;
    }
    Stop(drive);
  }

  // Returns whether the motor may be running. Only the input's task may call
  // this.
  [[nodiscard]] bool Running() const noexcept { return state_ != State::kOff; }

 private:
  enum class State : std::uint8_t {
    kOff,
    kRunning,   // The motor has run since startedUs_.
    kStopping,  // A write failed, so Tick() must switch the motor off.
  };

  std::uint64_t lengthUs_;
  std::atomic<bool> on_{true};
  // Only the input's task uses these.
  State state_ = State::kOff;
  std::uint64_t startedUs_ = 0;
};

// Turns a board's buzz on and off for the application, from any task. `pulse`
// must outlive this object.
class MotorPulseSwitch final : public core::Haptics {
 public:
  explicit constexpr MotorPulseSwitch(MotorPulse& pulse) noexcept : pulse_(pulse) {}

  bool On() noexcept override { return pulse_.On(); }
  void SetOn(bool on) noexcept override { pulse_.SetOn(on); }

 private:
  MotorPulse& pulse_;
};

}  // namespace bn::hw
