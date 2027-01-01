#pragma once

#include <driver/gpio.h>

#include <cstdint>

#include "core/power.h"
#include "hw/power_on_hold.h"

// Distinguishes a press of Power that is meant to start the device from a bump
// of the key. The X4, the Eegoread A4, and the Metalio E-Ink 4 use it, because
// any press of Power connects the battery of these boards. docs/power.md
// explains the design (Holding Power to start).
//
// After a start from power-off, the key must stay down until the chip has run
// for core::kHoldUs, or the firmware switches the device off again. The
// firmware prepares its first page during that time. Only the panel's first
// refresh waits.

namespace bn::hw {

// The press that started the board. The board's power port owns the only
// instance.
class StartPress {
 public:
  // `key` is the Power key's pin, and `downLevel` its level while the key is
  // down. Make the pin an input before you call Confirm().
  constexpr StartPress(gpio_num_t key, int downLevel) noexcept : key_(key), downLevel_(downLevel) {}

  // Begins to check the press, if the chip started from power-off. After any
  // other start, such as a restart or a wake from deep sleep, the functions
  // below do nothing. Call it once, before the application runs
  // (BringUpBoard()).
  void Watch() noexcept;

  // Records whether the key is down in a reading taken at `nowUs`, a time on
  // ESP-IDF's timer. The task that reads the keys calls this function for each
  // reading that matches the state that its sampler has accepted
  // (InputSampler::Settled(), core/input.h). StartPress therefore detects a key
  // that comes up while the application prepares the first page.
  void See(bool down, std::uint64_t nowUs) noexcept { (void)hold_.Look(down, nowUs); }

  // Waits until the chip has run for core::kHoldUs. If the key came up before
  // that, this function switches the device off through `power`, and does not
  // return. If the port detects USB power, the device stays on, because a cable
  // can also start a board. A port may detect a computer only once the computer
  // communicates with the chip, so this function checks for USB power after the
  // wait.
  //
  // Only the first call does this. Later calls return immediately. The panel's
  // driver calls Confirm() before each refresh, so that a bump never changes
  // what the panel shows. Call it only from the application's task, so that it
  // never cuts the power during a write to the card.
  void Confirm(core::Power& power) noexcept;

 private:
  gpio_num_t key_;
  int downLevel_;
  bool confirmed_ = false;
  PowerOnHold hold_;
};

}  // namespace bn::hw
