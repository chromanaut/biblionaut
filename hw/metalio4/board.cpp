#include "metalio4/board.h"

#include <driver/gpio.h>
#include <driver/i2c_master.h>
#include <esp_rom_sys.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <utility>

#include "esp32/board_clock.h"
#include "esp32/bring_up.h"
#include "esp32/loop.h"
#include "hw/platform.h"
#include "metalio4/power.h"
#include "parts/tca9555.h"
#include "parts/try_again.h"

namespace bn::hw {

namespace {

constexpr gpio_num_t kPinData = GPIO_NUM_41;
constexpr gpio_num_t kPinClock = GPIO_NUM_42;
// The board's name, which the shared functions put at the start of each
// line they log (esp32/bring_up.h).
constexpr const char* kBoard = "Metalio 4";

// The vibration motor, which runs while the pin is high.
constexpr gpio_num_t kPinMotor = GPIO_NUM_44;
// The card's DAT3, which selects the card on its SPI bus
// (metalio4/card_bus.cpp).
constexpr gpio_num_t kPinCardSelect = GPIO_NUM_46;

// The expander: a TCA9555 (parts/tca9555.h).
constexpr std::uint8_t kExpanderAddress = 0x20;

// The expander's lines that this firmware drives (board.h), as bits of
// their ports.
constexpr unsigned kAmplifier = 0x10U;          // P04.
constexpr unsigned kPanelAndCardPower = 0x20U;  // P05.
constexpr unsigned kMainPower = 0x40U;          // P06.
constexpr unsigned kTouchReset = 0x02U;         // P11.
constexpr unsigned kSwitchOffPulse = 0x08U;     // P13.

// How many times the start tries to set the rails, and how long it waits
// before each further try. Both were chosen, not measured.
constexpr int kRailTries = 3;
constexpr std::uint32_t kRailsAgainUs = 1'000;

// The pulses that switch the board off, as the maker's firmware sends them
// until the power goes. This firmware stops after 5 s, since USB power can
// keep the board on.
constexpr int kSwitchOffPulses = 25;
constexpr std::uint32_t kSwitchOffPulseMs = 100;

// The clock: a PCF8563.
constexpr std::uint8_t kClock = 0x51;
// The touch controller: a CST816S, whose chip ID is in register 0xA7 (0xB4
// for a CST816S) and its firmware's version in 0xA9. It answers only while
// it is awake, and it sleeps until a finger touches the panel.
constexpr std::uint8_t kTouch = 0x15;
constexpr std::uint8_t kTouchChipId = 0xA7;
constexpr std::uint8_t kTouchFirmware = 0xA9;
// The charger: a CX25601N, with its part in register 0x38 and its status in
// registers 0x1E and 0x1F, as the maker's firmware reads them.
constexpr std::uint8_t kCharger = 0x6B;
constexpr std::uint8_t kChargerPart = 0x38;
constexpr std::uint8_t kChargerStatus = 0x1E;

i2c_master_bus_handle_t bus = nullptr;
// The expander, which starts once the board is detected.
Tca9555 expander;
// The expander's registers before the firmware changed them.
Tca9555::Registers expanderFound{};
bool expanderFoundRead = false;
// The level of the card's DAT3 before the firmware drove it, with the
// chip's pulls off: high if the board pulls the line up itself.
bool cardSelectFoundHigh = false;
bool keysReady = false;
// Set once the board is switching off. The switch-off sets it before it takes
// the expander's lock to stop the motor, so a change to the motor that holds
// the lock after that sees it (SetMetalio4Motor()).
std::atomic<bool> switchingOff{false};

constexpr std::uint64_t Bit(gpio_num_t pin) noexcept { return 1ULL << static_cast<unsigned>(std::to_underlying(pin)); }

// Reads `count` bytes from register `reg` of the part at `address`.
bool Read(std::uint8_t address, std::uint8_t reg, std::uint8_t* out, std::size_t count) noexcept {
  return ReadI2cPart(bus, address, reg, out, count);
}

bool LooksLikeMetalio4() noexcept { return Tca9555::Answers(bus, kExpanderAddress) && I2cClockAnswers(bus, kClock); }

// Makes a pin an output at `high`, and then releases any hold on it, so that
// the pin goes straight from a held level to this one.
void Drive(gpio_num_t pin, bool high) noexcept {
  gpio_set_level(pin, high ? 1 : 0);
  gpio_config_t config = {};
  config.pin_bit_mask = Bit(pin);
  config.mode = GPIO_MODE_OUTPUT;
  (void)gpio_config(&config);
  gpio_set_level(pin, high ? 1 : 0);
  gpio_hold_dis(pin);
}

// Reads the card's DAT3 with the chip's pulls off, and leaves it an input
// that the chip pulls up, as the maker's firmware keeps it, until the card's
// bus drives it.
void LookAtCardSelect() noexcept {
  gpio_hold_dis(kPinCardSelect);
  gpio_config_t config = {};
  config.pin_bit_mask = Bit(kPinCardSelect);
  config.mode = GPIO_MODE_INPUT;
  (void)gpio_config(&config);
  esp_rom_delay_us(200);
  cardSelectFoundHigh = gpio_get_level(kPinCardSelect) != 0;
  config.pull_up_en = GPIO_PULLUP_ENABLE;
  (void)gpio_config(&config);
}

i2c_master_bus_handle_t Look() noexcept {
  // A firmware may hold these pins while it sleeps, and a hold outlasts a
  // restart of the processor.
  gpio_hold_dis(kPinData);
  gpio_hold_dis(kPinClock);
  bus = NewBoardI2cBus(kPinData, kPinClock);
  if (bus == nullptr) {
    return nullptr;
  }
  bool metalio = LooksLikeMetalio4();
  esp_rom_delay_us(2000);
  metalio = metalio && LooksLikeMetalio4();
  if (!metalio || !expander.Start(bus, kExpanderAddress)) {
    // Not an E-Ink 4: release the pins, and do nothing more with them.
    i2c_del_master_bus(bus);
    bus = nullptr;
    return nullptr;
  }
  // The bus rests with both lines high, partly by the chip's own pull-ups,
  // which light sleep would switch off. A line that then sank would look to
  // the parts on the bus like the start of a transfer.
  KeepPinThroughSleep(kPinData);
  KeepPinThroughSleep(kPinClock);
  expanderFoundRead = expander.Read(expanderFound);
  // A restart in the middle of a buzz would otherwise leave the motor
  // running. Light sleep must not let its line float.
  Drive(kPinMotor, false);
  KeepPinThroughSleep(kPinMotor);
  LookAtCardSelect();
  // Without this write, the panel and the card may have no power.
  const bool set = TryAgain(
      kRailTries, [] { return expander.Set(0, kAmplifier | kPanelAndCardPower | kMainPower, kPanelAndCardPower); },
      [] { esp_rom_delay_us(kRailsAgainUs); });
  if (!set) {
    esp_rom_printf("%s: the expander rejected the settings for the power of the panel and the card\n", kBoard);
  }
  return bus;
}

// A line of the expander's port 0, as the part it controls sees it.
const char* LineState(const Tca9555::Registers& registers, unsigned line) noexcept {
  if ((unsigned{registers[6]} & line) != 0) {
    return (unsigned{registers[0]} & line) != 0 ? "an input that reads high" : "an input that reads low";
  }
  return (unsigned{registers[2]} & line) != 0 ? "high" : "low";
}

void SayExpander() noexcept {
  if (expanderFoundRead) {
    expander.Say(kBoard, "as found", expanderFound);
  } else {
    esp_rom_printf("%s: expander at 0x%02X: the first read failed\n", kBoard, expander.Address());
  }
  Tca9555::Registers now{};
  if (!expander.Read(now)) {
    esp_rom_printf("%s: expander: the read failed\n", kBoard);
    return;
  }
  expander.Say(kBoard, "now", now);
  esp_rom_printf(
      "%s: rails: the panel's and the card's power (P05) %s, the main rail (P06) %s, the amplifier (P04) %s\n", kBoard,
      LineState(now, kPanelAndCardPower), LineState(now, kMainPower), LineState(now, kAmplifier));
  esp_rom_printf("%s: the USB socket's switch (P00) is %s\n", kBoard, LineState(now, 0x01U));
}

void SayTouch() noexcept {
  std::uint8_t id = 0;
  std::uint8_t firmware = 0;
  if (!Read(kTouch, kTouchChipId, &id, 1) || !Read(kTouch, kTouchFirmware, &firmware, 1)) {
    esp_rom_printf("%s: touch: no answer at 0x15, as while the controller sleeps\n", kBoard);
    return;
  }
  esp_rom_printf("%s: touch: chip ID %02X%s, firmware %02X\n", kBoard, id, id == 0xB4 ? ", a CST816S" : "", firmware);
}

void SayPower() noexcept {
  SayBattery(kBoard, Metalio4PowerPort());
  std::uint8_t part = 0;
  std::array<std::uint8_t, 2> status{};
  if (!Read(kCharger, kChargerPart, &part, 1) || !Read(kCharger, kChargerStatus, status.data(), status.size())) {
    esp_rom_printf("%s: charger: no answer at 0x6B\n", kBoard);
    return;
  }
  esp_rom_printf("%s: charger: part %02X, registers 1E and 1F: %02X %02X\n", kBoard, part, status[0], status[1]);
}

void SayKeys() noexcept {
  ReadyMetalio4Keys();
  std::uint16_t inputs = 0;
  if (!ReadMetalio4Inputs(inputs)) {
    esp_rom_printf("%s: keys: the expander's inputs cannot be read\n", kBoard);
    return;
  }
  esp_rom_printf("%s: keys: volume up (P10) %s, volume down (P07) %s, power (GPIO3) %s, BOOT (GPIO0) %s\n", kBoard,
                 (unsigned{inputs} & kMetalio4VolumeUp) == 0 ? "down" : "up",
                 (unsigned{inputs} & kMetalio4VolumeDown) == 0 ? "down" : "up",
                 gpio_get_level(kMetalio4Power) == 0 ? "down" : "up",
                 gpio_get_level(kMetalio4Boot) == 0 ? "down" : "up");
}

}  // namespace

const I2cBoard kMetalio4Board{I2cBoard::DetectOnce<Look, kPinData, kPinClock>};

void ReadyMetalio4Keys() noexcept {
  if (!kMetalio4Board.Found() || keysReady) {
    return;
  }
  gpio_config_t config = {};
  config.pin_bit_mask = Bit(kMetalio4Boot) | Bit(kMetalio4Power);
  config.mode = GPIO_MODE_INPUT;
  config.pull_up_en = GPIO_PULLUP_ENABLE;
  (void)gpio_config(&config);
  // Light sleep must not switch the pull-ups off: a reading just after the
  // chip wakes could then find a key down.
  KeepPullUpThroughSleep(kMetalio4Boot);
  KeepPullUpThroughSleep(kMetalio4Power);
  keysReady = true;
}

bool ReadMetalio4Inputs(std::uint16_t& inputs) noexcept { return kMetalio4Board.Found() && expander.Inputs(inputs); }

void ResetMetalio4Touch() noexcept {
  if (!kMetalio4Board.Found()) {
    return;
  }
  (void)expander.Set(1, kTouchReset, 0);
  // The controller needs 5 ms; the maker's firmware holds the line for 10.
  // A delay of n ticks can end just after n - 1, hence the extra tick.
  vTaskDelay(pdMS_TO_TICKS(10) + 1);
  (void)expander.Set(1, kTouchReset, kTouchReset);
}

bool SetMetalio4Motor(bool on) noexcept {
  if (!kMetalio4Board.Found()) {
    return false;
  }
  const Tca9555::Held held(expander);
  if (switchingOff.load(std::memory_order_acquire)) {
    // The switch-off keeps the rail on: only the motor's own line changes.
    gpio_set_level(kPinMotor, 0);
    return !on;
  }
  if (on) {
    if (!expander.SetPort(held, 0, kMainPower, kMainPower)) {
      return false;
    }
    gpio_set_level(kPinMotor, 1);
    return true;
  }
  gpio_set_level(kPinMotor, 0);
  return expander.SetPort(held, 0, kMainPower, 0);
}

void PulseMetalio4Off() noexcept {
  if (!kMetalio4Board.Found()) {
    return;
  }
  switchingOff.store(true, std::memory_order_release);
  {
    const Tca9555::Held held(expander);
    gpio_set_level(kPinMotor, 0);
  }
  // The maker's firmware has both rails on while it sends the pulses.
  (void)expander.Set(0, kPanelAndCardPower | kMainPower, kPanelAndCardPower | kMainPower);
  expander.Pulse(1, kSwitchOffPulse, kSwitchOffPulses, kSwitchOffPulseMs);
  (void)expander.Set(1, kSwitchOffPulse, kSwitchOffPulse);
}

void SayMetalio4Board() noexcept {
  if (!kMetalio4Board.Found()) {
    esp_rom_printf("%s: this is not an E-Ink 4 (no TCA9555 and PCF8563 on GPIO 41 and 42)\n", kBoard);
    return;
  }
  SayI2cAnswering(kBoard, bus);
  SayExpander();
  StartBoardClock(kBoard, bus);
  SayI2cMotion(kBoard, bus);
  SayTouch();
  SayPower();
  SayKeys();
  esp_rom_printf("%s: card: DAT3 (GPIO46) read %s before the firmware pulled it up\n", kBoard,
                 cardSelectFoundHigh ? "high" : "low");
  SayPsram(kBoard);
}

const char* PortName() noexcept { return kMetalio4Board.Found() ? "metalio4" : "not a metalio4"; }

}  // namespace bn::hw
