#include "x3/wall_clock.h"

#include <esp_rom_sys.h>

#include <array>
#include <cstdint>
#include <cstdio>

#include "core/wall_clock.h"
#include "esp32/bring_up.h"
#include "esp32/i2c_registers.h"
#include "parts/ds1307.h"
#include "xteink/board.h"

namespace bn::hw {

namespace {

constexpr const char* kBoard = "X3";

// Written once, at start, before the application runs.
core::WallClock* started = nullptr;

}  // namespace

void StartX3Clock() noexcept {
  static I2cRegisters port;
  static Ds1307 clock(port, core::EarliestWallTime());
  // The registers as they are, which identify a chip that the driver does
  // not know.
  std::array<std::uint8_t, Ds1307::kLookBytes> registers{};
  if (!port.Start(X3Bus(), Ds1307::kAddress, Ds1307::kBusHz) || !port.Read(0, registers)) {
    esp_rom_printf("%s: clock: the read failed\n", kBoard);
    return;
  }
  char line[(registers.size() * 3) + 1];
  std::size_t length = 0;
  for (const std::uint8_t value : registers) {
    length += static_cast<std::size_t>(std::snprintf(line + length, sizeof(line) - length, " %02X", value));
  }
  esp_rom_printf("%s: clock: registers 00 to 1F:%s\n", kBoard, line);
  const bool known = clock.Start();
  esp_rom_printf("%s: clock: the chip is %s\n", kBoard, Ds1307::ChipName(clock.Found()));
  if (known) {
    started = &clock;
    SayWallClock(kBoard, clock);
  }
}

core::WallClock* X3WallClock() noexcept { return started; }

}  // namespace bn::hw
