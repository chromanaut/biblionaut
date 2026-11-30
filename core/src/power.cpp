#include "core/power.h"

namespace bn::core {

const char* PowerModeName(PowerMode mode) noexcept {
  switch (mode) {
    case PowerMode::kAwake:
      return "awake";
    case PowerMode::kLightSleep:
      return "light";
    case PowerMode::kLowClock:
      return "clock";
  }
  return "awake";
}

}  // namespace bn::core
