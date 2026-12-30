#include "papers3/board.h"

#include <driver/gpio.h>
#include <driver/i2c_master.h>
#include <esp_err.h>
#include <esp_rom_sys.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>

#include "core/power.h"
#include "esp32/bare_i2c_pins.h"
#include "esp32/board_clock.h"
#include "esp32/bring_up.h"
#include "esp32/crash_action.h"
#include "esp32/loop.h"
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

// The clock: a BM8563, whose registers are a PCF8563's.
constexpr std::uint8_t kClock = 0x51;
// The motion sensor: Bosch's BMI270, whose register 0x00 is its chip ID.
constexpr std::uint8_t kMotion = 0x68;
constexpr std::uint8_t kMotionChipId = 0x00;
constexpr std::uint8_t kBmi270Id = 0x24;

i2c_master_bus_handle_t bus = nullptr;

bool AddDevice(std::uint8_t address, i2c_master_dev_handle_t& device) noexcept {
  return AddI2cPart(bus, address, device);
}

// Reads `count` bytes from register `reg` of the device at `address`.
bool Read(std::uint8_t address, std::uint8_t reg, std::uint8_t* out, std::size_t count) noexcept {
  return ReadI2cPart(bus, address, reg, out, count);
}

// Whether the motion sensor returns its chip ID.
bool MotionAnswers() noexcept {
  std::uint8_t id = 0;
  return Read(kMotion, kMotionChipId, &id, 1) && id == kBmi270Id;
}

bool LooksLikePaperS3() noexcept { return I2cClockAnswers(bus, kClock) && MotionAnswers(); }

// Holds the panel's two power pins low, as outputs whose level can also be
// read back (SayPanelPins()), also while the chip is in light sleep. The last
// run may have left both high, so they fall in the order in which a refresh
// lowers them (papers3/panel.h).
void HoldPanelOff() noexcept {
  gpio_config_t config = {};
  config.pin_bit_mask = (1ULL << unsigned{std::to_underlying(kPaperS3PanelLogic)}) |
                        (1ULL << unsigned{std::to_underlying(kPaperS3PanelHighVoltages)});
  config.mode = GPIO_MODE_INPUT_OUTPUT;
  gpio_set_level(kPaperS3PanelHighVoltages, 0);
  esp_rom_delay_us(kPaperS3HighVoltagesDownUs);
  gpio_set_level(kPaperS3PanelLogic, 0);
  gpio_config(&config);
  gpio_set_level(kPaperS3PanelHighVoltages, 0);
  gpio_set_level(kPaperS3PanelLogic, 0);
  KeepPinThroughSleep(kPaperS3PanelLogic);
  KeepPinThroughSleep(kPaperS3PanelHighVoltages);
}

// Lowers the panel's two power pins in a crash (esp32/crash_action.h), in the
// same order. They keep their levels through the restart, and the panel would
// stay driven until the firmware starts again and finds the board. It lowers
// them whether or not one is high: that takes no transfer, and does nothing to
// a pin that is low.
void LowerPanelPinsInCrash() noexcept {
  LowerPinInCrash(kPaperS3PanelHighVoltages);
  esp_rom_delay_us(kPaperS3HighVoltagesDownUs);
  LowerPinInCrash(kPaperS3PanelLogic);
}

i2c_master_bus_handle_t Look() noexcept {
  bus = NewBoardI2cBus(kPinData, kPinClock);
  if (bus == nullptr) {
    return nullptr;
  }
  bool papers3 = LooksLikePaperS3();
  esp_rom_delay_us(2000);
  papers3 = papers3 && LooksLikePaperS3();
  if (!papers3) {
    // Not a PaperS3: release the pins, and do nothing more with them.
    i2c_del_master_bus(bus);
    bus = nullptr;
    return nullptr;
  }
  HoldPanelOff();
  SetCrashAction(&LowerPanelPinsInCrash);
  // The bus rests with both lines high, partly by the chip's own pull-ups,
  // which light sleep would switch off. A line that then sank would look to
  // the parts on the bus like the start of a transfer.
  KeepPinThroughSleep(kPinData);
  KeepPinThroughSleep(kPinClock);
  return bus;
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
                 gpio_get_level(kPaperS3PanelLogic) == 0 ? "low, off" : "HIGH",
                 gpio_get_level(kPaperS3PanelHighVoltages) == 0 ? "low, off" : "HIGH");
}

}  // namespace

const I2cBoard kPaperS3Board{I2cBoard::DetectOnce<Look, kPinData, kPinClock>};

void SayPaperS3Board() noexcept {
  if (!kPaperS3Board.Found()) {
    esp_rom_printf("PaperS3: this is not a PaperS3 (no BM8563 and BMI270 on GPIO 41 and 42)\n");
    return;
  }
  SayI2cAnswering(kBoard, bus);
  StartBoardClock(kBoard, bus);
  SayMotion();
  SayTouch();
  SayPower();
  SayPanelPins();
  SayPsram(kBoard);
}

const char* PortName() noexcept { return kPaperS3Board.Found() ? "papers3" : "not a papers3"; }

}  // namespace bn::hw
