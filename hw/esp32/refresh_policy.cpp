#include "hw/refresh_policy.h"

#include "device_traits.h"
#include "hw/platform.h"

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

}  // namespace bn::hw
