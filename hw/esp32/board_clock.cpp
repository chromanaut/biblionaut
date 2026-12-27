#include "esp32/board_clock.h"

#include <driver/i2c_master.h>
#include <esp_rom_sys.h>

#include "core/wall_clock.h"
#include "esp32/bring_up.h"
#include "esp32/i2c_registers.h"
#include "hw/platform.h"
#include "parts/pcf8563.h"

namespace bn::hw {

namespace {

// Written once, at start, before the application runs.
core::WallClock* started = nullptr;

}  // namespace

void StartBoardClock(const char* board, i2c_master_bus_handle_t bus) noexcept {
  static I2cRegisters port;
  static Pcf8563 clock(port, core::EarliestWallTime());
  SayI2cClock(board, bus, Pcf8563::kAddress);
  if (!port.Start(bus, Pcf8563::kAddress, kBoardI2cHz)) {
    return;
  }
  // The board identified itself by this clock, or found it beside the parts
  // that identify it, so the application has the clock even if it misses one
  // transfer now.
  if (!clock.Start()) {
    esp_rom_printf("%s: clock: its output, timer and alarm could not be switched off\n", board);
  }
  started = &clock;
  SayWallClock(board, clock);
}

core::WallClock* SystemWallClock() noexcept { return started; }

}  // namespace bn::hw
