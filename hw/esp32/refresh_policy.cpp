#include "hw/refresh_policy.h"

#include "device_config.h"

namespace bn::hw {

RefreshPolicy SystemRefreshPolicy() noexcept {
#ifdef BN_REFRESH_TRIAL
  return RefreshFor(SystemDevice(), BN_REFRESH_TRIAL);
#else
  return RefreshFor(SystemDevice());
#endif
}

}  // namespace bn::hw
