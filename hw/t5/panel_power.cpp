#include "t5/panel_power.h"

#include <driver/i2c_master.h>
#include <esp_err.h>
#include <esp_rom_sys.h>
#include <esp_timer.h>

#include <array>
#include <cstdint>

#include "esp32/bring_up.h"
#include "parts/tps65185.h"
#include "parts/try_again.h"
#include "t5/board.h"

namespace bn::hw {

namespace {

// The wait before StopDriving() tries to lower OE again, the one that the
// power chip's lines have (Tps65185::kLowerTries).
constexpr std::uint32_t kDriversOffAgainUs = 1'000;

}  // namespace

bool T5PanelPower::AddChip() noexcept {
  report_ = {};
  i2c_master_bus_handle_t bus = kT5Board.Bus();
  if (bus == nullptr) {
    report_.failed = "not a T5";
    return false;
  }
  if (device_ == nullptr && !AddI2cPart(bus, Tps65185::kAddress, device_)) {
    device_ = nullptr;
    report_.failed = "adding the chip to the bus";
    return false;
  }
  return true;
}

void T5PanelPower::StopDriving() noexcept {
  (void)SetMode(false);
  (void)TryAgain(
      Tps65185::kLowerTries, [this] { return SetOutputEnable(false); }, [this] { WaitUs(kDriversOffAgainUs); });
}

bool T5PanelPower::SetOutputs(unsigned outputs) noexcept {
  const bool enable = (outputs & kT5OutputEnable) != 0;
  driversMayBeOn_ = driversMayBeOn_ || enable;
  if (!SetT5PanelOutputs(outputs)) {
    return false;
  }
  outputs_ = outputs;
  driversMayBeOn_ = enable;
  return true;
}

bool T5PanelPower::SetOutputEnable(bool high) noexcept {
  if (!chip_.IsUp()) {
    return false;
  }
  return SetOutputs(high ? (outputs_ | kT5OutputEnable) : (outputs_ & ~kT5OutputEnable));
}

bool T5PanelPower::SetMode(bool high) noexcept {
  if (!chip_.IsUp()) {
    return false;
  }
  return SetOutputs(high ? (outputs_ | kT5Mode) : (outputs_ & ~kT5Mode));
}

bool T5PanelPower::SetLines(unsigned lines) noexcept {
  return SetOutputs(((lines & Tps65185::kWakeUp) != 0 ? kT5Wakeup : 0U) |
                    ((lines & Tps65185::kPowerUp) != 0 ? kT5PowerUp : 0U) |
                    ((lines & Tps65185::kVcomControl) != 0 ? kT5VcomControl : 0U));
}

bool T5PanelPower::Read(std::uint8_t reg, std::uint8_t& value) noexcept {
  return device_ != nullptr && i2c_master_transmit_receive(device_, &reg, 1, &value, 1, kBoardI2cTimeoutMs) == ESP_OK;
}

bool T5PanelPower::Write(std::uint8_t reg, std::uint8_t value) noexcept {
  const std::array<std::uint8_t, 2> bytes = {reg, value};
  return device_ != nullptr && i2c_master_transmit(device_, bytes.data(), bytes.size(), kBoardI2cTimeoutMs) == ESP_OK;
}

std::uint64_t T5PanelPower::NowUs() noexcept { return static_cast<std::uint64_t>(esp_timer_get_time()); }

void T5PanelPower::WaitUs(std::uint32_t us) noexcept { esp_rom_delay_us(us); }

}  // namespace bn::hw
