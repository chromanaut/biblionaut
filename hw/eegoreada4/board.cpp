#include "eegoreada4/board.h"

#include <driver/gpio.h>
#include <driver/i2c_master.h>
#include <esp_err.h>
#include <esp_rom_sys.h>

#include <atomic>
#include <cstdint>
#include <utility>

#include "core/power.h"
#include "eegoreada4/cw2015.h"
#include "eegoreada4/power.h"
#include "esp32/bring_up.h"
#include "hw/platform.h"

namespace bn::hw {

namespace {

constexpr gpio_num_t kPinData = GPIO_NUM_2;
constexpr gpio_num_t kPinClock = GPIO_NUM_1;
// The board's name, which the shared functions put at the start of each
// line they log (esp32/bring_up.h).
constexpr const char* kBoard = "Eegoread A4";

// The card's power or the battery's divider, by the unit (board.h).
constexpr gpio_num_t kPinCardPower = GPIO_NUM_6;
// High enables the front light's driver.
constexpr gpio_num_t kPinLightEnable = GPIO_NUM_12;

// The clock: a PCF8563. Register 0x02 holds the seconds in BCD below its top
// bit.
constexpr std::uint8_t kClock = 0x51;
constexpr std::uint8_t kClockSeconds = 0x02;
constexpr std::uint8_t kTouch = 0x40;
constexpr std::uint8_t kLight = 0x36;

// How long the light's driver gets to come up once it is enabled.
constexpr std::uint32_t kLightEnableUs = 10'000;

enum class Gauge : std::uint8_t { kUnknown, kPresent, kAbsent };

std::atomic<bool> looked{false};
bool found = false;
Gauge gaugeState = Gauge::kUnknown;
i2c_master_bus_handle_t bus = nullptr;

constexpr std::uint64_t Bit(gpio_num_t pin) noexcept { return 1ULL << static_cast<unsigned>(std::to_underlying(pin)); }

bool Answers(std::uint8_t address) noexcept { return i2c_master_probe(bus, address, kBoardI2cTimeoutMs) == ESP_OK; }

// Whether the clock returns seconds in BCD.
bool ClockAnswers() noexcept {
  std::uint8_t seconds = 0xFF;
  if (!ReadI2cPart(bus, kClock, kClockSeconds, &seconds, 1)) {
    return false;
  }
  const unsigned bcd = unsigned{seconds} & 0x7FU;
  return (bcd & 0x0FU) <= 9 && (bcd >> 4U) <= 5;
}

// The touch controller may not answer while the maker's firmware holds it in
// reset, as it does while it sleeps, and older units have no gauge. So either
// of the two will do.
bool LooksLikeEegoreadA4(esp_err_t& gauge) noexcept {
  if (!ClockAnswers()) {
    return false;
  }
  gauge = i2c_master_probe(bus, Cw2015::kAddress, kBoardI2cTimeoutMs);
  return gauge == ESP_OK || Answers(kTouch);
}

// Drives a pin, whose level can also be read back, and then releases any hold
// on it, so that the pin goes straight from the held level to this one.
void Drive(gpio_num_t pin, bool high) noexcept {
  gpio_set_level(pin, high ? 1 : 0);
  gpio_config_t config = {};
  config.pin_bit_mask = Bit(pin);
  config.mode = GPIO_MODE_INPUT_OUTPUT;
  gpio_config(&config);
  gpio_set_level(pin, high ? 1 : 0);
  gpio_hold_dis(pin);
}

void Look() noexcept {
  bus = NewBoardI2cBus(kPinData, kPinClock);
  if (bus == nullptr) {
    return;
  }
  esp_err_t first = ESP_FAIL;
  esp_err_t second = ESP_FAIL;
  const bool eegoread = LooksLikeEegoreadA4(first);
  esp_rom_delay_us(2000);
  if (!eegoread || !LooksLikeEegoreadA4(second)) {
    // Not an A4: release the pins, and do nothing more with them.
    i2c_del_master_bus(bus);
    bus = nullptr;
    return;
  }
  Drive(kEegoreadA4PowerHold, true);
  // Either reply identifies a newer unit. Only two negative acknowledgements
  // identify an older one. On a bus error, low keeps a newer unit's card on
  // and leaves an older unit's unused battery divider off.
  if (first == ESP_OK || second == ESP_OK) {
    gaugeState = Gauge::kPresent;
  } else if (first == ESP_ERR_NOT_FOUND && second == ESP_ERR_NOT_FOUND) {
    gaugeState = Gauge::kAbsent;
  }
  Drive(kPinCardPower, gaugeState == Gauge::kAbsent);
  gpio_deep_sleep_hold_dis();
  found = true;
}

void SayPower() noexcept {
  if (gaugeState == Gauge::kAbsent) {
    esp_rom_printf("%s: battery: no gauge answers at 0x62: an older unit, whose battery this firmware does not read\n",
                   kBoard);
    return;
  }
  core::Power& power = EegoreadA4PowerPort();
  if (!power.Start()) {
    esp_rom_printf("%s: battery: %s\n", kBoard,
                   gaugeState == Gauge::kPresent ? "the CW2015 could not be started"
                                                 : "could not tell whether a gauge is present");
    return;
  }
  const core::BatteryReading battery = power.Battery();
  const EegoreadA4Gauge gauge = EegoreadA4ReadGauge();
  esp_rom_printf("%s: battery: ", kBoard);
  if (battery.ok) {
    esp_rom_printf("%u mV", unsigned{battery.millivolts});
  } else {
    esp_rom_printf("voltage unavailable");
  }
  if (gauge.percent) {
    esp_rom_printf(", %u percent", unsigned{*gauge.percent});
  } else {
    esp_rom_printf(", charge unavailable");
  }
  if (gauge.version) {
    esp_rom_printf(", by a CW2015 (version %02X)", unsigned{*gauge.version});
  } else {
    esp_rom_printf(", by a CW2015 (version unavailable)");
  }
  esp_rom_printf("; %s\n", gpio_get_level(kEegoreadA4Charging) != 0 ? "charging" : "not charging");
}

void SayLight() noexcept {
  Drive(kPinLightEnable, true);
  esp_rom_delay_us(kLightEnableUs);
  const bool answers = Answers(kLight);
  gpio_set_level(kPinLightEnable, 0);
  esp_rom_printf("%s: front light: %s at 0x36\n", kBoard, answers ? "an LM3630A answers" : "no LM3630A answers");
}

void SayPins() noexcept {
  esp_rom_printf("%s: keys: Up (GPIO5) %s, Down (GPIO7) %s, Power (GPIO8) %s\n", kBoard,
                 gpio_get_level(kEegoreadA4Up) == 0 ? "down" : "up",
                 gpio_get_level(kEegoreadA4Down) == 0 ? "down" : "up",
                 gpio_get_level(kEegoreadA4Power) != 0 ? "down" : "up");
  esp_rom_printf("%s: power pins: the board's (GPIO4) %s; GPIO6 %s\n", kBoard,
                 gpio_get_level(kEegoreadA4PowerHold) != 0 ? "high, held on" : "LOW",
                 gpio_get_level(kPinCardPower) != 0 ? "high" : "low, the card's power on");
}

}  // namespace

bool IsEegoreadA4() noexcept {
  if (!looked.load(std::memory_order_acquire)) {
    Look();
    looked.store(true, std::memory_order_release);
  }
  return found;
}

i2c_master_bus_handle_t EegoreadA4Bus() noexcept { return IsEegoreadA4() ? bus : nullptr; }

void ReadyEegoreadA4Keys() noexcept {
  gpio_config_t low = {};
  low.pin_bit_mask = Bit(kEegoreadA4Up) | Bit(kEegoreadA4Down);
  low.mode = GPIO_MODE_INPUT;
  low.pull_up_en = GPIO_PULLUP_ENABLE;
  gpio_config(&low);
  gpio_config_t high = {};
  high.pin_bit_mask = Bit(kEegoreadA4Power) | Bit(kEegoreadA4Charging);
  high.mode = GPIO_MODE_INPUT;
  high.pull_down_en = GPIO_PULLDOWN_ENABLE;
  gpio_config(&high);
}

bool EegoreadA4MayHaveGauge() noexcept { return IsEegoreadA4() && gaugeState != Gauge::kAbsent; }

void SayEegoreadA4Board() noexcept {
  if (!IsEegoreadA4()) {
    esp_rom_printf("%s: this is not an A4 (no PCF8563 with a CW2015 or a GSLX680 on GPIO 1 and 2)\n", kBoard);
    return;
  }
  // The keys are inputs before the report reads them, as the input sets them
  // up later (eegoreada4/input.cpp).
  ReadyEegoreadA4Keys();
  SayI2cAnswering(kBoard, bus);
  SayI2cClock(kBoard, bus, kClock);
  SayPower();
  SayLight();
  SayPins();
  SayPsram(kBoard);
}

const char* DeviceFound() noexcept { return IsEegoreadA4() ? "eegoreada4" : "not an eegoreada4"; }

}  // namespace bn::hw
