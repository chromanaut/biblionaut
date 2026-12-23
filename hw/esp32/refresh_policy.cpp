#include "hw/refresh_policy.h"

#include "hw/platform.h"

namespace bn::hw {

RefreshPolicy SystemRefreshPolicy() noexcept {
#ifdef BN_REFRESH_TRIAL
  return RefreshFor(DeviceFound(), BN_REFRESH_TRIAL);
#else
  return RefreshFor(DeviceFound());
#endif
}

}  // namespace bn::hw
