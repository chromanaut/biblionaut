#include "hw/platform.h"

#include <esp_rom_sys.h>

#include "device_config.h"
#include "devices.h"
#include "esp32/flash_mapping.h"
#include "x3/wall_clock.h"
#include "xteink/board.h"
#include "xteink/power.h"

namespace bn::hw {

// The X4 reads its battery and USB power on two pins that are the X3's I2C bus,
// so each device needs its own port.
core::Power& SystemPower() noexcept { return FindBoard() == Board::kX3 ? X3Power() : X4Power(); }

core::Light* SystemLight() noexcept { return nullptr; }

core::Haptics* SystemHaptics() noexcept { return nullptr; }

// Null on an X4, which has no clock.
core::WallClock* SystemWallClock() noexcept { return X3WallClock(); }

const DeviceConfig& SystemDevice() noexcept { return FindBoard() == Board::kX3 ? kX3Config : kX4Config; }

void BringUpBoard() noexcept {
  InstallFlashMappingPool();
  if (FindBoard() == Board::kX4) {
    X4ReleaseHoldPin();
    X4WatchPowerOn();
    return;
  }
  StartX3Clock();
  core::Power& power = X3Power();
  if (!power.Start()) {
    esp_rom_printf("X3: battery: the gauge does not answer\n");
    return;
  }
  const core::BatteryReading battery = power.Battery();
  if (battery.ok) {
    esp_rom_printf("X3: battery: %u mV", unsigned{battery.millivolts});
  } else {
    esp_rom_printf("X3: battery: voltage unavailable");
  }
  const core::BatteryCurrent current = power.Current();
  if (current.ok) {
    esp_rom_printf(", %d mA, gauge reports %u of %u mAh (%u percent)\n", int{current.milliamps},
                   unsigned{current.remainingMah}, unsigned{current.fullMah}, unsigned{current.percent});
  } else {
    esp_rom_printf(", current and charge unavailable\n");
  }
}

}  // namespace bn::hw
