#include "metalio4plus/touch_sleep.h"

#include <driver/i2c_master.h>
#include <esp_err.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <array>
#include <cstdint>

#include "esp32/bring_up.h"
#include "metalio4plus/board.h"
#include "parts/tca9555.h"

namespace bn::hw::metalio4plus {

namespace {

// P12, on the expander's port 1, which resets the touch controller, the modem
// and the camera, low to reset.
constexpr unsigned kResetPort = 1;
constexpr unsigned kSharedReset = 0x04U;

// The shortest reset that the controller takes (the FT6336U's datasheet, table
// 3-5), and the ticks that last at least as long. The first tick of a delay can
// come at once, so the delay has one more than the whole ticks that hold the
// time.
constexpr std::uint32_t kResetMs = 5;
constexpr TickType_t kResetTicks = pdMS_TO_TICKS(kResetMs + portTICK_PERIOD_MS - 1) + 1;

// The controller's power mode, which 3 puts into hibernation (FocalTech's
// register map for the FT6x36 series, ID_G_PMODE).
constexpr std::uint8_t kPowerMode = 0xA5;
constexpr std::uint8_t kHibernate = 0x03;

// How long HibernateTouch() waits for the chip ID after a reset, which came
// 1.58 s after it on the device, and for the silence after the command to
// hibernate, which came 0.12 s after it; and how often it looks.
constexpr std::int64_t kStartMs = 2500;
constexpr std::int64_t kStopMs = 300;
constexpr TickType_t kLookTicks = pdMS_TO_TICKS(10);

// Whether the controller answers with its chip ID.
bool Answers(i2c_master_bus_handle_t bus) noexcept {
  std::uint8_t id = 0;
  return ReadI2cPart(bus, kTouch, kTouchChipId, &id, 1) && id == kFt6336uId;
}

bool CommandHibernation(i2c_master_bus_handle_t bus) noexcept {
  i2c_master_dev_handle_t device = nullptr;
  if (!AddI2cPart(bus, kTouch, device)) {
    return false;
  }
  constexpr std::array<std::uint8_t, 2> kBytes = {kPowerMode, kHibernate};
  const bool written = i2c_master_transmit(device, kBytes.data(), kBytes.size(), kBoardI2cTimeoutMs) == ESP_OK;
  i2c_master_bus_rm_device(device);
  return written;
}

std::uint16_t MsSince(std::int64_t fromUs) noexcept {
  return static_cast<std::uint16_t>((esp_timer_get_time() - fromUs) / 1000);
}

// Waits until the controller answers with its chip ID, or no longer does,
// whichever `answering` says, for at most `mostMs`. Returns whether it came to
// that, and sets `tookMs` to how long it took.
bool Await(i2c_master_bus_handle_t bus, bool answering, std::int64_t mostMs, std::uint16_t& tookMs) noexcept {
  const std::int64_t from = esp_timer_get_time();
  while (esp_timer_get_time() - from <= mostMs * 1000) {
    if (Answers(bus) == answering) {
      tookMs = MsSince(from);
      return true;
    }
    vTaskDelay(kLookTicks);
  }
  return false;
}

}  // namespace

bool ResetTouch(Tca9555& expander) noexcept {
  Tca9555::PortLines before;
  {
    const Tca9555::Held held(expander);
    if (!expander.ReadPort(held, kResetPort, before) || !expander.SetPort(held, kResetPort, kSharedReset, 0)) {
      return false;
    }
  }
  vTaskDelay(kResetTicks);
  const Tca9555::Held held(expander);
  return expander.RestorePort(held, kResetPort, before);
}

void HibernateTouch(i2c_master_bus_handle_t bus, Tca9555& expander, ParkedBoard& park) noexcept {
  if (!Answers(bus) && !(ResetTouch(expander) && Await(bus, true, kStartMs, park.touchUpMs))) {
    park.touch = TouchPark::kNoAnswer;
    return;
  }
  if (!CommandHibernation(bus)) {
    park.touch = TouchPark::kRefused;
    return;
  }
  park.touch = Await(bus, false, kStopMs, park.touchDownMs) ? TouchPark::kAsleep : TouchPark::kStillAnswers;
}

}  // namespace bn::hw::metalio4plus
