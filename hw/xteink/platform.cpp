#include "hw/platform.h"

#include "xteink/board.h"
#include "xteink/power.h"

namespace bn::hw {

// The X4 and the X3 have the same chip, but they read their batteries in
// different ways, and the pins on which the X4 reads its battery and its USB
// power are the X3's I2C wires. The port returned depends on which of the
// two devices this is.
core::Power& SystemPower() noexcept { return FindBoard() == Board::kX3 ? X3Power() : X4Power(); }

core::Light* SystemLight() noexcept { return nullptr; }

core::Haptics* SystemHaptics() noexcept { return nullptr; }

bool HasButtonRow() noexcept { return true; }

const char* PortName() noexcept { return BoardName(FindBoard()); }

void BringUpBoard() noexcept {
  if (FindBoard() == Board::kX4) {
    X4ConfirmPowerOn();
  }
}

}  // namespace bn::hw
