#include "hw/refresh_policy.h"

#include "device_config.h"
#include "hw/refresh_trials.h"

namespace bn::hw {

RefreshPolicy SystemRefreshPolicy() noexcept {
#ifdef BN_REFRESH_TRIAL
  return RefreshFor(SystemDevice(), BN_REFRESH_TRIAL);
#else
  return RefreshFor(SystemDevice());
#endif
}

// In a frame trial the port reads its own panel controller.
#ifndef BN_FRAME_TRIAL
bool FirstFrameSent() noexcept { return false; }
#endif

}  // namespace bn::hw
