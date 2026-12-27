#include "t5/panel_controller.h"

#include "core/display.h"
#include "t5/board.h"
#include "t5/panel_bus.h"
#include "t5/panel_power.h"

namespace bn::hw {

S3PanelController& T5Panel() noexcept {
  static T5PanelPower supply(kT5VcomMv);
  static S3PanelController instance(supply, kT5PanelPins, kEd047tc1,
                                    {.found = []() noexcept { return kT5Board.Found(); },
                                     .turn = core::PanelTurn::kClockwise,
                                     .taskName = "bn_t5_panel"});
  return instance;
}

}  // namespace bn::hw
