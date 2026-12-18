#include "papers3/board.h"

#include <driver/gpio.h>
#include <driver/i2c_master.h>
#include <esp_err.h>
#include <esp_rom_sys.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <utility>

#include "core/power.h"
#include "esp32/bring_up.h"
#include "hw/platform.h"
#include "papers3/power.h"
#include "parts/gt911.h"

namespace bn::hw {

namespace {

constexpr gpio_num_t kPinData = GPIO_NUM_41;
constexpr gpio_num_t kPinClock = GPIO_NUM_42;
// The board's name, which the shared functions put at the start of each
// line they log (esp32/bring_up.h).
constexpr const char* kBoard = "PaperS3";

// The panel's power pins (board.h), each low while the panel is off.
constexpr gpio_num_t kPinPanelLogic = GPIO_NUM_45;  // EPD_PWR.
constexpr gpio_num_t kPinPanelHigh = GPIO_NUM_46;   // BST_EN.

// The clock: a BM8563, whose registers are a PCF8563's. Register 0x02 holds
// the seconds in BCD below its top bit.
constexpr std::uint8_t kClock = 0x51;
constexpr std::uint8_t kClockSeconds = 0x02;
// The motion sensor: Bosch's BMI270, whose register 0x00 is its chip ID.
constexpr std::uint8_t kMotion = 0x68;
constexpr std::uint8_t kMotionChipId = 0x00;
constexpr std::uint8_t kBmi270Id = 0x24;

std::atomic<bool> looked{false};
bool found = false;
i2c_master_bus_handle_t bus = nullptr;

bool AddDevice(std::uint8_t address, i2c_master_dev_handle_t& device) noexcept {
  return AddI2cPart(bus, address, device);
}

// Reads `count` bytes from register `reg` of the device at `address`.
bool Read(std::uint8_t address, std::uint8_t reg, std::uint8_t* out, std::size_t count) noexcept {
  return ReadI2cPart(bus, address, reg, out, count);
}

// Whether the clock returns seconds in BCD.
bool ClockAnswers() noexcept {
  std::uint8_t seconds = 0xFF;
  if (!Read(kClock, kClockSeconds, &seconds, 1)) {
    return false;
  }
  const unsigned bcd = unsigned{seconds} & 0x7FU;
  return (bcd & 0x0FU) <= 9 && (bcd >> 4U) <= 5;
}

// Whether the motion sensor returns its chip ID.
bool MotionAnswers() noexcept {
  std::uint8_t id = 0;
  return Read(kMotion, kMotionChipId, &id, 1) && id == kBmi270Id;
}

bool LooksLikePaperS3() noexcept { return ClockAnswers() && MotionAnswers(); }

// Holds the panel's two power pins low, as outputs whose level can also be
// read back (SayPanelPins()).
void HoldPanelOff() noexcept {
  gpio_config_t config = {};
  config.pin_bit_mask =
      (1ULL << unsigned{std::to_underlying(kPinPanelLogic)}) | (1ULL << unsigned{std::to_underlying(kPinPanelHigh)});
  config.mode = GPIO_MODE_INPUT_OUTPUT;
  gpio_set_level(kPinPanelLogic, 0);
  gpio_set_level(kPinPanelHigh, 0);
  gpio_config(&config);
  gpio_set_level(kPinPanelLogic, 0);
  gpio_set_level(kPinPanelHigh, 0);
}

void Look() noexcept {
  bus = NewBoardI2cBus(kPinData, kPinClock);
  if (bus == nullptr) {
    return;
  }
  bool papers3 = LooksLikePaperS3();
  esp_rom_delay_us(2000);
  papers3 = papers3 && LooksLikePaperS3();
  if (!papers3) {
    // Not a PaperS3: release the pins, and do nothing more with them.
    i2c_del_master_bus(bus);
    bus = nullptr;
    return;
  }
  HoldPanelOff();
  found = true;
}

void SayMotion() noexcept {
  std::uint8_t id = 0;
  if (!Read(kMotion, kMotionChipId, &id, 1)) {
    esp_rom_printf("PaperS3: motion sensor: the read failed\n");
    return;
  }
  esp_rom_printf("PaperS3: motion sensor: chip ID %02X%s\n", id, id == kBmi270Id ? ", a BMI270" : "");
}

void SayTouch() noexcept {
  for (const std::uint8_t address : kPaperS3TouchAddresses) {
    i2c_master_dev_handle_t device = nullptr;
    if (!AddDevice(address, device)) {
      continue;
    }
    const std::array<std::uint8_t, 2> reg = {static_cast<std::uint8_t>(Gt911::kProductRegister >> 8U),
                                             static_cast<std::uint8_t>(Gt911::kProductRegister & 0xFFU)};
    std::array<std::uint8_t, 4> product{};
    const bool read = i2c_master_transmit_receive(device, reg.data(), reg.size(), product.data(), product.size(),
                                                  kBoardI2cTimeoutMs) == ESP_OK;
    i2c_master_bus_rm_device(device);
    if (read) {
      esp_rom_printf("PaperS3: touch: at 0x%02X, product %02X %02X %02X %02X\n", address, product[0], product[1],
                     product[2], product[3]);
      return;
    }
  }
  esp_rom_printf("PaperS3: touch: no answer at 0x14 or 0x5D\n");
}

void SayPower() noexcept {
  core::Power& power = PaperS3Power();
  if (!power.Start()) {
    esp_rom_printf("PaperS3: battery: power monitoring could not be set up\n");
    return;
  }
  const core::BatteryReading battery = power.Battery();
  if (battery.ok) {
    esp_rom_printf("PaperS3: battery: %u mV (%u to %u)%s", unsigned{battery.millivolts}, unsigned{battery.least},
                   unsigned{battery.most}, battery.calibrated ? "" : ", uncalibrated");
  } else {
    esp_rom_printf("PaperS3: battery: voltage unavailable");
  }
  // Report presence and voltage from the same set of samples.
  const int usb = PaperS3UsbDetectMillivolts();
  if (usb >= 0) {
    esp_rom_printf("; USB power %s (%d mV on USB_DET)", usb > kPaperS3UsbPresentMv ? "present" : "absent", usb);
  } else {
    esp_rom_printf("; USB_DET unavailable");
  }
  esp_rom_printf("; %s\n", PaperS3Charging() ? "charging" : "not charging");
}

void SayPanelPins() noexcept {
  esp_rom_printf("PaperS3: panel's power pins: logic (GPIO45) %s, high voltages (GPIO46) %s\n",
                 gpio_get_level(kPinPanelLogic) == 0 ? "low, off" : "HIGH",
                 gpio_get_level(kPinPanelHigh) == 0 ? "low, off" : "HIGH");
}

}  // namespace

bool IsPaperS3() noexcept {
  if (!looked.load(std::memory_order_acquire)) {
    Look();
    looked.store(true, std::memory_order_release);
  }
  return found;
}

i2c_master_bus_handle_t PaperS3Bus() noexcept { return IsPaperS3() ? bus : nullptr; }

void SayPaperS3Board() noexcept {
  if (!IsPaperS3()) {
    esp_rom_printf("PaperS3: this is not a PaperS3 (no BM8563 and BMI270 on GPIO 41 and 42)\n");
    return;
  }
  SayI2cAnswering(kBoard, bus);
  SayI2cClock(kBoard, bus, kClock);
  SayMotion();
  SayTouch();
  SayPower();
  SayPanelPins();
  SayPsram(kBoard);
}

const char* DeviceFound() noexcept { return IsPaperS3() ? "papers3" : "not a papers3"; }

}  // namespace bn::hw
