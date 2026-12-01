#include "esp32c3/board.h"
#include "hw/plane_controller.h"
#include "hw/platform.h"
#include "xteink/panels.h"

namespace bn::hw {

// The X4 and the X3 have the same chip and the same pins to their panels,
// but controllers of different kinds: which driver is used goes by which of
// the two this is, found on the X3's I2C wires the first time it is asked.
hw::PlaneController& SystemPlaneController() noexcept { return FindBoard() == Board::kX3 ? X3Panel() : X4Panel(); }

}  // namespace bn::hw
