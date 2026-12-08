#include "hw/plane_controller.h"
#include "hw/platform.h"
#include "xteink/board.h"
#include "xteink/panels.h"

namespace bn::hw {

// The X4 and the X3 have the same chip and the same pins to their panels,
// but different kinds of controller. The driver returned depends on which of
// the two devices this is, which FindBoard() detects on the X3's I2C wires
// the first time it is called.
hw::PlaneController& SystemPlaneController() noexcept { return FindBoard() == Board::kX3 ? X3Panel() : X4Panel(); }

}  // namespace bn::hw
