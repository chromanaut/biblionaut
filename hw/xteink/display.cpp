#include "hw/plane_controller.h"
#include "hw/platform.h"
#include "xteink/board.h"
#include "xteink/panels.h"

namespace bn::hw {

// The panels of the X4 and the X3 are on the same pins, but have different
// kinds of controller.
hw::PlaneController& SystemPlaneController() noexcept { return FindBoard() == Board::kX3 ? X3Panel() : X4Panel(); }

}  // namespace bn::hw
