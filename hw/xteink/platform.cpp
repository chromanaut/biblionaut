#include "hw/platform.h"

#include "xteink/board.h"
#include "xteink/power.h"

namespace bn::hw {

// The X4 and the X3 have the same chip, but their batteries are read in
// different ways, and the pins the X4 reads its battery and its USB power
// on are the X3's I2C wires: which port is used goes by which of the two
// this is.
core::Power& SystemPower() noexcept { return FindBoard() == Board::kX3 ? X3Power() : X4Power(); }

const char* PortName() noexcept { return BoardName(FindBoard()); }

void BringUpBoard() noexcept {}

}  // namespace bn::hw
