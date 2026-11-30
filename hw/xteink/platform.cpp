#include "hw/platform.h"

#include "esp32c3/board.h"

namespace bn::hw {

namespace {

// The X4 and the X3 stay awake. The chip can sleep, but which of a device's
// pins can wake it, and what of it has to be switched off first for it to
// draw little, have not been found out yet.
class AwakePower final : public core::Power {
 public:
  bool CanSleep() noexcept override { return false; }
  void Sleep() noexcept override {}
};

}  // namespace

core::Power& SystemPower() noexcept {
  static AwakePower instance;
  return instance;
}

const char* PortName() noexcept { return BoardName(FindBoard()); }

}  // namespace bn::hw
