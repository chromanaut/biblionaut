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

// P12, which resets the touch controller, the modem, and the camera while it is
// low.
constexpr unsigned kResetPort = 1;
constexpr unsigned kSharedReset = 0x04U;

// The shortest reset that the controller's datasheet allows (FT6336U, table
// 3-5), and the ticks that last at least as long. The first tick of a delay can
// come immediately, so the delay has one tick more than the time requires.
constexpr std::uint32_t kResetMs = 5;
constexpr TickType_t kResetTicks = pdMS_TO_TICKS(kResetMs + portTICK_PERIOD_MS - 1) + 1;

// The controller's power mode, which 3 puts into hibernation (FocalTech's
// register map for the FT6x36 series, ID_G_PMODE).
constexpr std::uint8_t kPowerMode = 0xA5;
constexpr std::uint8_t kHibernate = 0x03;

// The longest wait for the chip ID after a reset, which took 1.58 s on a
// device, and for silence after the command to hibernate, which took 0.12 s.
constexpr std::int64_t kStartMs = 2500;
constexpr std::int64_t kStopMs = 300;
constexpr TickType_t kLookTicks = pdMS_TO_TICKS(10);

// Returns whether the controller answers with its chip ID.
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

// Waits for up to `mostMs` until the controller answers with its chip ID, or,
// if `answering` is false, until it stops answering. Returns whether that
// happened, and sets `tookMs` to the time that it took.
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
    const Tca9555::Lock lock(expander);
    if (!expander.ReadPort(lock, kResetPort, before) || !expander.SetPort(lock, kResetPort, kSharedReset, 0)) {
      return false;
    }
  }
  vTaskDelay(kResetTicks);
  const Tca9555::Lock lock(expander);
  return expander.RestorePort(lock, kResetPort, before);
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
