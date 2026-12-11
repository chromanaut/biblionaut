#include "t5/panel_controller.h"

#include "core/display.h"
#include "s3panel/panel_supply.h"
#include "t5/board.h"
#include "t5/panel_bus.h"
#include "t5/panel_power.h"

namespace bn::hw {

namespace {

// The TPS65185 as a refresh uses it (t5/panel_controller.h).
class T5PanelSupply final : public PanelSupply {
 public:
  [[nodiscard]] bool Up() noexcept override {
    report_ = {};
    return power_.Up(report_);  // Up() switches everything off again when it fails.
  }
  [[nodiscard]] bool Drive() noexcept override { return power_.SetOutputEnable(true) && power_.SetMode(true); }
  void StopDriving() noexcept override {
    (void)power_.SetMode(false);
    (void)power_.SetOutputEnable(false);
  }
  void Down() noexcept override { (void)power_.Down(report_); }

 private:
  T5PanelPower power_{kT5VcomMv};
  PanelPowerReport report_;
};

}  // namespace

S3PanelController& T5Panel() noexcept {
  static T5PanelSupply supply;
  static S3PanelController instance(supply, kT5PanelPins, kEd047tc1,
                                    {.found = &IsT5, .turn = core::PanelTurn::kClockwise, .taskName = "bn_t5_panel"});
  return instance;
}

}  // namespace bn::hw
