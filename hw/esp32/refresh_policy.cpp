#include "hw/refresh_policy.h"

#include "device_traits.h"
#include "hw/platform.h"
#if defined(BN_FRAME_TRIAL) && BN_PAPERS3_PANEL
#include "papers3/panel.h"
#elif defined(BN_FRAME_TRIAL) && BN_T5_PANEL
#include "t5/panel_controller.h"
#endif

namespace bn::hw {

RefreshTrials SystemRefreshTrials() noexcept { return SystemTraits().trials; }

bool HasButtonRow() noexcept { return SystemTraits().buttonRow; }

RefreshPolicy SystemRefreshPolicy() noexcept {
#ifdef BN_REFRESH_TRIAL
  return RefreshFor(SystemTraits(), BN_REFRESH_TRIAL);
#else
  return RefreshFor(SystemTraits());
#endif
}

bool FirstFrameSent() noexcept {
#if defined(BN_FRAME_TRIAL) && BN_PAPERS3_PANEL
  return PaperS3Panel().FirstFrameSent();
#elif defined(BN_FRAME_TRIAL) && BN_T5_PANEL
  return T5Panel().FirstFrameSent();
#else
  return false;
#endif
}

}  // namespace bn::hw
