#include "eegoreada4/board.h"

#include <driver/gpio.h>
#include <driver/i2c_master.h>
#include <esp_err.h>
#include <esp_rom_sys.h>

#include <cstdint>
#include <utility>

#include "core/power.h"
#include "eegoreada4/cw2015.h"
#include "eegoreada4/light.h"
#include "eegoreada4/power.h"
#include "esp32/board_clock.h"
#include "esp32/bring_up.h"
#include "esp32/loop.h"
#include "hw/platform.h"

namespace bn::hw {

namespace {

constexpr gpio_num_t kPinData = GPIO_NUM_2;
constexpr gpio_num_t kPinClock = GPIO_NUM_1;
// The start of each line of the startup report.
constexpr const char* kBoard = "Eegoread A4";

// The card's power on a newer unit, and the battery's divider on an older one
// (docs/eegoreada4.md, Two kinds of unit).
constexpr gpio_num_t kPinCardPower = GPIO_NUM_6;

// The clock: a PCF8563.
constexpr std::uint8_t kClock = 0x51;

enum class Gauge : std::uint8_t { kUnknown, kPresent, kAbsent };

Gauge gaugeState = Gauge::kUnknown;
i2c_master_bus_handle_t bus = nullptr;

constexpr std::uint64_t Bit(gpio_num_t pin) noexcept { return 1ULL << static_cast<unsigned>(std::to_underlying(pin)); }

bool Answers(std::uint8_t address) noexcept { return i2c_master_probe(bus, address, kBoardI2cTimeoutMs) == ESP_OK; }

// Returns whether the clock and either the gauge or the touch controller
// answer, and sets `gauge` to the result of the gauge's probe. Either part is
// enough. Older units have no gauge, and the touch controller may not answer if
// the maker's firmware has put it in reset for sleep.
bool LooksLikeEegoreadA4(esp_err_t& gauge) noexcept {
  if (!I2cClockAnswers(bus, kClock)) {
    return false;
  }
  gauge = i2c_master_probe(bus, Cw2015::kAddress, kBoardI2cTimeoutMs);
  return gauge == ESP_OK || Answers(kEegoreadTouchAddress);
}

// Drives a pin whose level the firmware also reads. It releases any hold last,
// so that the pin changes directly from the held level to this one. The maker's
// firmware holds pins while the device sleeps, and a hold outlasts a restart.
void Drive(gpio_num_t pin, bool high) noexcept {
  gpio_set_level(pin, high ? 1 : 0);
  gpio_config_t config = {};
  config.pin_bit_mask = Bit(pin);
  config.mode = GPIO_MODE_INPUT_OUTPUT;
  gpio_config(&config);
  gpio_set_level(pin, high ? 1 : 0);
  gpio_hold_dis(pin);
}

i2c_master_bus_handle_t Look() noexcept {
  bus = NewBoardI2cBus(kPinData, kPinClock);
  if (bus == nullptr) {
    return nullptr;
  }
  esp_err_t first = ESP_FAIL;
  esp_err_t second = ESP_FAIL;
  const bool eegoread = LooksLikeEegoreadA4(first);
  esp_rom_delay_us(2000);
  if (!eegoread || !LooksLikeEegoreadA4(second)) {
    // On another board, these pins may be connected to anything.
    i2c_del_master_bus(bus);
    bus = nullptr;
    return nullptr;
  }
  Drive(kEegoreadA4PowerHold, true);
  // One reply identifies a newer unit. Only two negative acknowledgements
  // identify an older one. After a bus error, GPIO6 stays low, which keeps a
  // newer unit's card on and an older unit's battery divider off.
  if (first == ESP_OK || second == ESP_OK) {
    gaugeState = Gauge::kPresent;
  } else if (first == ESP_ERR_NOT_FOUND && second == ESP_ERR_NOT_FOUND) {
    gaugeState = Gauge::kAbsent;
  }
  Drive(kPinCardPower, gaugeState == Gauge::kAbsent);
  gpio_deep_sleep_hold_dis();
  // Light sleep must not switch the card's power. The power port keeps the
  // board's own power on (eegoreada4/power.cpp).
  KeepPinThroughSleep(kPinCardPower);
  // Light sleep would switch off the chip's pull-ups, which help to keep both
  // lines high. The parts on the bus would take a falling line for the start of
  // a transfer.
  KeepPinThroughSleep(kPinData);
  KeepPinThroughSleep(kPinClock);
  return bus;
}

void SayPower() noexcept {
  const bool older = gaugeState == Gauge::kAbsent;
  core::Power& power = EegoreadA4PowerPort();
  if (!power.Start()) {
    const char* why = "could not tell whether a gauge is present";
    if (gaugeState == Gauge::kPresent) {
      why = "the CW2015 could not be started";
    } else if (older) {
      why = "an older unit, without a gauge, whose analog pin could not be set up";
    }
    esp_rom_printf("%s: battery: %s\n", kBoard, why);
    return;
  }
  const core::BatteryReading battery = power.Battery();
  if (older) {
    esp_rom_printf("%s: battery: %u mV (%u to %u) on GPIO10, of an older unit without a gauge; %s\n", kBoard,
                   unsigned{battery.millivolts}, unsigned{battery.least}, unsigned{battery.most},
                   gpio_get_level(kEegoreadA4Charging) != 0 ? "charging" : "not charging");
    return;
  }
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
  const bool answers = EegoreadLight() != nullptr;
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

const I2cBoard kEegoreadA4Board{I2cBoard::DetectOnce<Look, kPinData, kPinClock>};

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
  // Without these, a reading just after the chip wakes could find a key down,
  // or the battery charging.
  KeepPullUpThroughSleep(kEegoreadA4Up);
  KeepPullUpThroughSleep(kEegoreadA4Down);
  KeepPullDownThroughSleep(kEegoreadA4Power);
  KeepPullDownThroughSleep(kEegoreadA4Charging);
}

bool EegoreadA4MayHaveGauge() noexcept { return kEegoreadA4Board.Found() && gaugeState != Gauge::kAbsent; }

void SayEegoreadA4Board() noexcept {
  if (!kEegoreadA4Board.Found()) {
    esp_rom_printf("%s: this is not an A4 (no PCF8563 with a CW2015 or a GSLX680 on GPIO 1 and 2)\n", kBoard);
    return;
  }
  // The report reads the keys before the input starts (eegoreada4/input.cpp).
  ReadyEegoreadA4Keys();
  SayI2cAnswering(kBoard, bus);
  StartBoardClock(kBoard, bus);
  SayPower();
  SayLight();
  SayPins();
  SayPsram(kBoard);
}

const char* PortName() noexcept { return kEegoreadA4Board.Found() ? "eegoreada4" : "not an eegoreada4"; }

}  // namespace bn::hw
