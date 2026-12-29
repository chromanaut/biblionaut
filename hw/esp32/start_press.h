#pragma once

#include <driver/gpio.h>

#include <cstdint>

#include "core/power.h"
#include "hw/power_on_hold.h"

// How a board that sleeps by switching off tells a press of Power that is meant
// to start it from a bump of the key, in a bag or as the device is held.
//
// Any press of the key gives the board its power. After a start from power-off,
// the key must therefore stay down until the chip has run for core::kHoldUs, or
// the firmware switches the device off again. The firmware does not wait for
// that before it works: it prepares its first page meanwhile, and only the
// panel's first refresh waits. The X4, the Eegoread A4 and the Metalio E-Ink 4
// start this way.

namespace bn::hw {

// The press that started one board. Its power port has the only instance.
class StartPress {
 public:
  // `key` is the Power key's pin, and `downLevel` the level that it reads while
  // the key is down. The board makes the pin an input before Confirm() reads it.
  constexpr StartPress(gpio_num_t key, int downLevel) noexcept : key_(key), downLevel_(downLevel) {}

  // Begins to watch the press, if the chip started from power-off. After any
  // other start, such as a restart or the end of deep sleep, the functions below
  // do nothing. Call it once, before the application runs (BringUpBoard()).
  void Watch() noexcept;

  // Notes whether the key is down in a reading taken at `nowUs`, the time on
  // ESP-IDF's timer. The task that reads the keys calls it for each reading that
  // the one before it agrees with, and so sees a key that comes up while the
  // application prepares the first page.
  void See(bool down, std::uint64_t nowUs) noexcept { (void)hold_.Look(down, nowUs); }

  // Waits until the chip has run for core::kHoldUs. If the key came up before
  // that, it switches the device off through `power`, which does not return,
  // unless the port finds USB power: plugging in a cable can start a board too,
  // with no key down. A port may learn of a computer only once the computer
  // talks to the chip, which is why this asks after the wait and not before.
  //
  // The first call settles this for good, and later ones return at once. The
  // panel's driver calls it before each refresh, in the application's task, so a
  // bump never changes what the panel shows, and no write to the card is under
  // way when the power goes. Not for use from another task.
  void Confirm(core::Power& power) noexcept;

 private:
  gpio_num_t key_;
  int downLevel_;
  bool confirmed_ = false;
  PowerOnHold hold_;
};

}  // namespace bn::hw
