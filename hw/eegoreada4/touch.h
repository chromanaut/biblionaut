#pragma once

#include <driver/i2c_master.h>

#include <cstdint>
#include <optional>
#include <span>

#include "core/input.h"
#include "eegoreada4/gslx680.h"

namespace bn::hw {

// Reads the touch panel of the Eegoread A4 and A4 Lite, through its controller
// (eegoreada4/gslx680.h) and the controller's interrupt (docs/eegoreada4.md,
// Touch). One task owns the object and makes all calls. Call Start() first.
// Then call Next() until Stopped() returns true, and at the end Stop(), also if
// Start() failed.
class EegoreadTouch final : private Gslx680::Port {
 public:
  // Resets the controller, loads its program, and enables its interrupt. This
  // takes about two seconds. Returns false if a step fails, or after
  // ParkEegoreadTouch().
  [[nodiscard]] bool Start() noexcept;
  // Returns whether the controller has failed, or ParkEegoreadTouch() has
  // stopped it.
  bool Stopped() const noexcept;
  // Waits for the controller's interrupt, or for a light sleep that the
  // controller ended, and reads the controller. While something is on the
  // glass, it also reads after 30 ms without an interrupt, in case it missed
  // the release. The caller must keep the chip awake while Touched() returns
  // true, because the chip misses interrupts during light sleep.
  std::optional<core::InputEvent> Next() noexcept;
  // Returns whether something was on the glass at the last call to Next().
  bool Touched() const noexcept { return controller_.Active(); }
  // Removes the interrupt, and holds the controller in reset. Counts a failure
  // (TouchUnavailable()), unless ParkEegoreadTouch() stopped the controller.
  void Stop() noexcept;

 private:
  bool Reset() noexcept override;
  bool Write(std::uint8_t reg, std::span<const std::uint8_t> data) noexcept override;
  bool Read(std::uint8_t reg, std::span<std::uint8_t> data) noexcept override;
  void Wait(unsigned ms) noexcept override;

  i2c_master_dev_handle_t device_ = nullptr;
  Gslx680 controller_;
  bool attached_ = false;
};

// Makes the touch task read the controller, if the controller has woken the
// chip from light sleep since the last call. The keys' timer calls this at each
// reading, which is due as soon as the chip wakes from a sleep of 5 ms or more.
void ReadTouchThatWokeTheChip() noexcept;
// Counts a failure of touch in the metric `touch_failed`.
void TouchUnavailable() noexcept;
// Stops touch until the next restart, for sleep and for switching off. Any task
// may call it. The touch task then ends its loop and calls Stop().
void ParkEegoreadTouch() noexcept;

}  // namespace bn::hw
