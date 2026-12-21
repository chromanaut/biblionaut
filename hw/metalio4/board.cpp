#include "metalio4/board.h"

#include <driver/gpio.h>
#include <driver/i2c_master.h>
#include <esp_err.h>
#include <esp_rom_sys.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <utility>

#include "core/power.h"
#include "esp32/bring_up.h"
#include "hw/platform.h"
#include "metalio4/power.h"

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

// The expander: a TCA9555. Its registers come in pairs, port 0 then port 1:
// the inputs, the outputs, the inputs' polarity, and the configuration (a
// bit set makes the line an input). A read continues into the next register
// only within a pair.
constexpr std::uint8_t kExpander = 0x20;
constexpr std::uint8_t kExpanderInputs = 0x00;
constexpr std::uint8_t kExpanderOutputs = 0x02;
constexpr std::uint8_t kExpanderConfiguration = 0x06;

// The expander's lines that this firmware drives (board.h), as bits of
// their ports.
constexpr unsigned kAmplifier = 0x10U;          // P04.
constexpr unsigned kPanelAndCardPower = 0x20U;  // P05.
constexpr unsigned kMainPower = 0x40U;          // P06.
constexpr unsigned kSwitchOffPulse = 0x08U;     // P13.

// The pulses that switch the board off, as the maker's firmware sends them
// until the power goes. This firmware stops after 5 s, since USB power can
// keep the board on.
constexpr int kSwitchOffPulses = 25;
constexpr TickType_t kSwitchOffPulseTicks = pdMS_TO_TICKS(100);

// The clock: a PCF8563. Register 0x02 holds the seconds in BCD below its
// top bit.
constexpr std::uint8_t kClock = 0x51;
constexpr std::uint8_t kClockSeconds = 0x02;
// The motion sensor: an SC7A20H at either address, whose WHO_AM_I register
// is 0x0F.
constexpr std::array<std::uint8_t, 2> kMotionAddresses = {0x19, 0x18};
constexpr std::uint8_t kMotionWhoAmI = 0x0F;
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

// The lock that each change to the expander's lines holds from its read of a
// port to its write (board.h). No interrupt takes it, and each task holds it
// only for a few transfers on the bus. Look() makes it, before any task can
// change a line.
class ExpanderLock {
 public:
  void Make() noexcept { handle_ = xSemaphoreCreateMutexStatic(&buffer_); }
  void Lock() noexcept { static_cast<void>(xSemaphoreTake(handle_, portMAX_DELAY)); }
  void Unlock() noexcept { static_cast<void>(xSemaphoreGive(handle_)); }

 private:
  StaticSemaphore_t buffer_{};
  SemaphoreHandle_t handle_ = nullptr;
};

ExpanderLock expanderLock;

// Holds the expander's lock for as long as it lives.
class ExpanderHeld {
 public:
  ExpanderHeld() noexcept { expanderLock.Lock(); }
  ~ExpanderHeld() { expanderLock.Unlock(); }
  ExpanderHeld(const ExpanderHeld&) = delete;
  ExpanderHeld& operator=(const ExpanderHeld&) = delete;
};

// The expander's eight registers, in pairs: inputs, outputs, polarity,
// configuration.
using ExpanderRegisters = std::array<std::uint8_t, 8>;

std::atomic<bool> looked{false};
bool found = false;
i2c_master_bus_handle_t bus = nullptr;
// The expander, once the board is detected.
i2c_master_dev_handle_t expander = nullptr;
// The expander's registers before the firmware changed them.
ExpanderRegisters expanderFound{};
bool expanderFoundRead = false;
// The level of the card's DAT3 before the firmware drove it, with the
// chip's pulls off: high if the board pulls the line up itself.
bool cardSelectFoundHigh = false;
bool keysReady = false;

constexpr std::uint64_t Bit(gpio_num_t pin) noexcept { return 1ULL << static_cast<unsigned>(std::to_underlying(pin)); }

// Reads `count` bytes from register `reg` of the part at `address`.
bool Read(std::uint8_t address, std::uint8_t reg, std::uint8_t* out, std::size_t count) noexcept {
  return ReadI2cPart(bus, address, reg, out, count);
}

bool ReadExpander(std::uint8_t reg, std::uint8_t* out, std::size_t count) noexcept {
  return expander != nullptr &&
         i2c_master_transmit_receive(expander, &reg, 1, out, count, kBoardI2cTimeoutMs) == ESP_OK;
}

bool WriteExpander(std::uint8_t reg, std::uint8_t value) noexcept {
  const std::array<std::uint8_t, 2> bytes = {reg, value};
  return expander != nullptr && i2c_master_transmit(expander, bytes.data(), bytes.size(), kBoardI2cTimeoutMs) == ESP_OK;
}

bool ReadExpander(ExpanderRegisters& registers) noexcept {
  for (std::size_t pair = 0; pair < registers.size(); pair += 2) {
    if (!ReadExpander(static_cast<std::uint8_t>(kExpanderInputs + pair), &registers[pair], 2)) {
      return false;
    }
  }
  return true;
}

// Whether an expander answers with a readable configuration.
bool ExpanderAnswers() noexcept {
  std::array<std::uint8_t, 2> configuration{};
  return Read(kExpander, kExpanderConfiguration, configuration.data(), configuration.size());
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

bool LooksLikeMetalio4() noexcept { return ExpanderAnswers() && ClockAnswers(); }

// Makes the lines in `mask` of the expander's port `port` (0 or 1) outputs
// at the levels that `levels` gives them, and leaves its other lines as they
// are. It writes the outputs before the configuration, so that a line that
// was an input never drives a level it should not. Call it with the
// expander's lock held (ExpanderHeld).
bool SetPort(unsigned port, unsigned mask, unsigned levels) noexcept {
  const auto outputsRegister = static_cast<std::uint8_t>(kExpanderOutputs + port);
  const auto configurationRegister = static_cast<std::uint8_t>(kExpanderConfiguration + port);
  std::uint8_t outputs = 0;
  std::uint8_t configuration = 0;
  if (!ReadExpander(outputsRegister, &outputs, 1) || !ReadExpander(configurationRegister, &configuration, 1)) {
    return false;
  }
  const unsigned wanted = (unsigned{outputs} & ~mask) | (levels & mask);
  return WriteExpander(outputsRegister, static_cast<std::uint8_t>(wanted)) &&
         ((unsigned{configuration} & mask) == 0 ||
          WriteExpander(configurationRegister, static_cast<std::uint8_t>(unsigned{configuration} & ~mask)));
}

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

void Look() noexcept {
  // A firmware may hold these pins while it sleeps, and a hold outlasts a
  // restart of the processor.
  gpio_hold_dis(kPinData);
  gpio_hold_dis(kPinClock);
  bus = NewBoardI2cBus(kPinData, kPinClock);
  if (bus == nullptr) {
    return;
  }
  bool metalio = LooksLikeMetalio4();
  esp_rom_delay_us(2000);
  metalio = metalio && LooksLikeMetalio4();
  if (!metalio || !AddI2cPart(bus, kExpander, expander)) {
    // Not an E-Ink 4: release the pins, and do nothing more with them.
    expander = nullptr;
    i2c_del_master_bus(bus);
    bus = nullptr;
    return;
  }
  expanderLock.Make();
  expanderFoundRead = ReadExpander(expanderFound);
  // A restart in the middle of a buzz would otherwise leave the motor
  // running.
  Drive(kPinMotor, false);
  LookAtCardSelect();
  {
    const ExpanderHeld held;
    (void)SetPort(0, kAmplifier | kPanelAndCardPower | kMainPower, kPanelAndCardPower);
  }
  found = true;
}

void SayExpanderRegisters(const char* when, const ExpanderRegisters& registers) noexcept {
  esp_rom_printf(
      "%s: expander at 0x%02X, %s: inputs %02X %02X, outputs %02X %02X, polarity %02X %02X, configuration %02X %02X\n",
      kBoard, kExpander, when, registers[0], registers[1], registers[2], registers[3], registers[4], registers[5],
      registers[6], registers[7]);
}

// A line of the expander's port 0, as the part it controls sees it.
const char* LineState(const ExpanderRegisters& registers, unsigned line) noexcept {
  if ((unsigned{registers[6]} & line) != 0) {
    return (unsigned{registers[0]} & line) != 0 ? "an input that reads high" : "an input that reads low";
  }
  return (unsigned{registers[2]} & line) != 0 ? "high" : "low";
}

void SayExpander() noexcept {
  if (expanderFoundRead) {
    SayExpanderRegisters("as found", expanderFound);
  } else {
    esp_rom_printf("%s: expander at 0x%02X: the first read failed\n", kBoard, kExpander);
  }
  ExpanderRegisters now{};
  if (!ReadExpander(now)) {
    esp_rom_printf("%s: expander: the read failed\n", kBoard);
    return;
  }
  SayExpanderRegisters("now", now);
  esp_rom_printf(
      "%s: rails: the panel's and the card's power (P05) %s, the main rail (P06) %s, the amplifier (P04) %s\n", kBoard,
      LineState(now, kPanelAndCardPower), LineState(now, kMainPower), LineState(now, kAmplifier));
  esp_rom_printf("%s: the USB socket's switch (P00) is %s\n", kBoard, LineState(now, 0x01U));
}

void SayMotion() noexcept {
  for (const std::uint8_t address : kMotionAddresses) {
    std::uint8_t id = 0;
    if (Read(address, kMotionWhoAmI, &id, 1)) {
      esp_rom_printf("%s: motion sensor: at 0x%02X, WHO_AM_I %02X\n", kBoard, address, id);
      return;
    }
  }
  esp_rom_printf("%s: motion sensor: no answer at 0x19 or 0x18\n", kBoard);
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
  core::Power& power = Metalio4PowerPort();
  if (!power.Start()) {
    esp_rom_printf("%s: battery: the gauge does not answer\n", kBoard);
  } else {
    const core::BatteryReading battery = power.Battery();
    const core::BatteryCurrent current = power.Current();
    if (battery.ok) {
      esp_rom_printf("%s: battery: %u mV", kBoard, unsigned{battery.millivolts});
    } else {
      esp_rom_printf("%s: battery: voltage unavailable", kBoard);
    }
    if (current.ok) {
      esp_rom_printf(", %d mA, %u of %u mAh (%u percent)\n", int{current.milliamps}, unsigned{current.remainingMah},
                     unsigned{current.fullMah}, unsigned{current.percent});
    } else {
      esp_rom_printf(", current and charge unavailable\n");
    }
  }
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

bool IsMetalio4() noexcept {
  if (!looked.load(std::memory_order_acquire)) {
    Look();
    looked.store(true, std::memory_order_release);
  }
  return found;
}

i2c_master_bus_handle_t Metalio4Bus() noexcept { return IsMetalio4() ? bus : nullptr; }

void ReadyMetalio4Keys() noexcept {
  if (!IsMetalio4() || keysReady) {
    return;
  }
  gpio_config_t config = {};
  config.pin_bit_mask = Bit(kMetalio4Boot) | Bit(kMetalio4Power);
  config.mode = GPIO_MODE_INPUT;
  config.pull_up_en = GPIO_PULLUP_ENABLE;
  (void)gpio_config(&config);
  keysReady = true;
}

bool ReadMetalio4Inputs(std::uint16_t& inputs) noexcept {
  std::array<std::uint8_t, 2> ports{};
  if (!IsMetalio4() || !ReadExpander(kExpanderInputs, ports.data(), ports.size())) {
    return false;
  }
  inputs = static_cast<std::uint16_t>(unsigned{ports[0]} | (unsigned{ports[1]} << 8U));
  return true;
}

void PulseMetalio4Off() noexcept {
  if (!IsMetalio4()) {
    return;
  }
  {
    // The maker's firmware has both rails on while it sends the pulses.
    const ExpanderHeld held;
    (void)SetPort(0, kPanelAndCardPower | kMainPower, kPanelAndCardPower | kMainPower);
  }
  for (int pulse = 0; pulse < kSwitchOffPulses; ++pulse) {
    {
      const ExpanderHeld held;
      (void)SetPort(1, kSwitchOffPulse, kSwitchOffPulse);
    }
    vTaskDelay(kSwitchOffPulseTicks);
    {
      const ExpanderHeld held;
      (void)SetPort(1, kSwitchOffPulse, 0);
    }
    vTaskDelay(kSwitchOffPulseTicks);
  }
  const ExpanderHeld held;
  (void)SetPort(1, kSwitchOffPulse, kSwitchOffPulse);
}

void SayMetalio4Board() noexcept {
  if (!IsMetalio4()) {
    esp_rom_printf("%s: this is not an E-Ink 4 (no TCA9555 and PCF8563 on GPIO 41 and 42)\n", kBoard);
    return;
  }
  SayI2cAnswering(kBoard, bus);
  SayExpander();
  SayI2cClock(kBoard, bus, kClock);
  SayMotion();
  SayTouch();
  SayPower();
  SayKeys();
  esp_rom_printf("%s: card: DAT3 (GPIO46) read %s before the firmware pulled it up\n", kBoard,
                 cardSelectFoundHigh ? "high" : "low");
  SayPsram(kBoard);
}

const char* DeviceFound() noexcept { return IsMetalio4() ? "metalio4" : "not a metalio4"; }

}  // namespace bn::hw
