#include "metalio4plus/board.h"

#include <driver/gpio.h>
#include <driver/i2c_master.h>
#include <esp_err.h>
#include <esp_rom_sys.h>
#include <esp_sleep.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <hal/usb_serial_jtag_ll.h>

#include <array>
#include <atomic>
#include <cinttypes>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <utility>

#include "esp32/bare_i2c_pins.h"
#include "esp32/board_clock.h"
#include "esp32/bring_up.h"
#include "esp32/crash_action.h"
#include "hw/platform.h"
#include "metalio4plus/light.h"
#include "metalio4plus/panel.h"
#include "metalio4plus/panel_lines.h"
#include "metalio4plus/power.h"
#include "metalio4plus/touch_sleep.h"
#include "parts/bare_i2c.h"
#include "parts/tca9555.h"

namespace bn::hw {

namespace {

constexpr gpio_num_t kPinData = GPIO_NUM_0;
constexpr gpio_num_t kPinClock = GPIO_NUM_1;
// The board's name, with which every line of the startup report begins
// (esp32/bring_up.h).
constexpr const char* kBoard = "Metalio 4 Plus";

// The expander's interrupt line, low from a change of an input until the
// firmware reads the inputs.
constexpr gpio_num_t kPinExpanderInterrupt = GPIO_NUM_2;

// The lines of port 0 and port 1 that ParkMetalio4PlusForSleep() makes outputs
// at low: the motor (P03), the amplifier (P04), the power of the camera and the
// screen (P05), the audio's route (P06), the pulses that switch the board off
// (P13), the power of the modem, Bluetooth, and the amplifier (P14), and the
// clock's interrupt (P16). The board pulls each of them low while it is an
// input, as measured on a device.
constexpr std::array<unsigned, 2> kParkedLow = {0x78U, 0x58U};

// P13, on port 1, and the pulses on it that switch the board off, as the
// maker's firmware sends them.
constexpr unsigned kSwitchOffPulse = 0x08U;
constexpr int kSwitchOffPulses = 15;
constexpr std::uint32_t kSwitchOffPulseMs = 100;

// The Menu key, which the maker calls BOOT.
constexpr gpio_num_t kPinBoot = GPIO_NUM_61;

// Switches the USB socket between the S31's two USB units: high for the
// USB-Serial-JTAG unit, and low for the high-speed unit. With the high-speed
// unit, the maker's firmware offers the card to a computer as a disk.
//
// The line must be low while no USB power is present, because the board
// otherwise leaves a voltage on the socket's VBUS, and a computer's USB-C port
// then does not attach the board (docs/metalio4plus.md, The USB socket). On a
// device, a Mac did not attach within 45 seconds if the firmware turned off
// only the unit's pad, and attached within a second if it also drove this line
// low. Nobody has tried this line alone.
constexpr gpio_num_t kPinUsbSwitch = GPIO_NUM_36;

// The addresses at which the firmware looks for the expander, in the order that
// the maker's firmware uses.
constexpr std::array<std::uint8_t, 8> kExpanderAddresses = {0x20, 0x24, 0x21, 0x22, 0x23, 0x25, 0x26, 0x27};

// The TPS65185's PWR_GOOD, P07.
constexpr unsigned kPowerGood = 0x80U;
// The time between the fall of PWRUP and the fall of WAKEUP, as in the maker's
// firmware.
constexpr TickType_t kBeforeSleep = pdMS_TO_TICKS(50);

// The clock: a PCF8563.
constexpr std::uint8_t kClock = 0x51;
// The register with the firmware version of the touch controller, an FT6336U.
constexpr std::uint8_t kTouchFirmware = 0xA6;

i2c_master_bus_handle_t bus = nullptr;
// The address at which an expander answered.
std::uint8_t expanderAddress = 0;
// Look() starts it once it has detected the board.
Tca9555 expander;
// The expander's registers before the firmware changed them.
Tca9555::Registers expanderFound{};
bool expanderFoundRead = false;
// The outputs and configuration of both ports before ParkMetalio4PlusForSleep()
// changed them.
std::array<Tca9555::PortLines, 2> linesBeforeSleep{};
bool savedBeforeSleep = false;  // Whether the park read both ports.
// Whether the board is parked. The power port's task sets it, and the input's
// timer reads it (SetMetalio4PlusMotor()).
std::atomic<bool> parked{false};
ParkedBoard parkedBoard;
// Whether the expander accepted the park's change to the TPS65185's lines, and
// its changes to the others.
bool panelParked = false;
bool othersParked = false;
// Whether any of the TPS65185's lines may be high: set before a change raises
// one, and cleared after a change has lowered them all. The crash action reads
// it, on either core.
std::atomic<bool> panelLinesHigh{false};

// Reads `count` bytes from register `reg` of the device at `address`.
bool Read(std::uint8_t address, std::uint8_t reg, std::uint8_t* out, std::size_t count) noexcept {
  return ReadI2cPart(bus, address, reg, out, count);
}

// Returns whether an expander answers with a readable configuration, and
// records its address.
bool ExpanderAnswers() noexcept {
  for (const std::uint8_t address : kExpanderAddresses) {
    if (Tca9555::Answers(bus, address)) {
      expanderAddress = address;
      return true;
    }
  }
  return false;
}

bool LooksLikeMetalio4Plus() noexcept { return ExpanderAnswers() && I2cClockAnswers(bus, kClock); }

// Lowers `lines` of the expander's port 0. The port's other lines stay as they
// are.
bool LowerPort0(unsigned lines) noexcept { return expander.Set(0, lines, 0); }

void WaitATick() noexcept { vTaskDelay(1); }

// Puts the TPS65185 to sleep, and switches the motor off.
void HoldPanelOff() noexcept {
  expanderFoundRead = expander.Read(expanderFound);
  // WAKEUP counts as high unless the expander drives it low, because the
  // TCA9555 pulls an input up.
  const unsigned outputs = expanderFound[2];
  const unsigned configuration = expanderFound[6];
  const bool awake = !expanderFoundRead || (configuration & kTpsWakeUp) != 0 || (outputs & kTpsWakeUp) != 0;
  if (!metalio4plus::HoldPanelOff(awake, &LowerPort0, &WaitATick, [] { vTaskDelay(kBeforeSleep); })) {
    esp_rom_printf("Metalio 4 Plus: the expander rejected the change that puts the panel's power chip to sleep\n");
  }
}

// Lowers the TPS65185's lines before the board sleeps. Leaves panelLinesHigh to
// the task that raises the lines: if the flag stays set, a crash only makes one
// write that changes nothing.
bool LowerPanelLines() noexcept { return metalio4plus::LowerPanelLines(&LowerPort0, &WaitATick); }

// Lowers the TPS65185's lines in a crash (esp32/crash_action.h), if one may be
// high. The expander would otherwise keep them through the restart, and the
// panel would stay driven until the firmware starts again. The panel's drivers
// go off first. One write then lowers the three lines: VCOM goes off
// immediately, and the chip lowers its rails in its own order
// (parts/tps65185.h).
void LowerPanelLinesInCrash() noexcept {
  if (!panelLinesHigh.load(std::memory_order_acquire)) {
    return;
  }
  constexpr std::uint8_t kOutputs0 = 0x02;  // The register of port 0's outputs.
  LowerPinInCrash(kMetalio4PlusOutputEnable);
  LowerPinInCrash(kMetalio4PlusMode);
  BareI2cPins pins(kPinData, kPinClock);
  (void)BareI2c(pins).LowerLines(expanderAddress, kOutputs0, static_cast<std::uint8_t>(kTpsLines | kMotor));
}

// Makes kPinUsbSwitch an output that connects the USB socket to the
// USB-Serial-JTAG unit. Sets the level before it enables the output, so that
// the line never drops low in between.
void SelectUsbSerialJtag() noexcept {
  gpio_hold_dis(kPinUsbSwitch);
  gpio_set_level(kPinUsbSwitch, 1);
  gpio_config_t config = {};
  config.pin_bit_mask = 1ULL << unsigned{std::to_underlying(kPinUsbSwitch)};
  config.mode = GPIO_MODE_OUTPUT;
  (void)gpio_config(&config);
  gpio_set_level(kPinUsbSwitch, 1);
  // The line must keep its level through a light sleep on the battery.
  KeepPinThroughSleep(kPinUsbSwitch);
}

i2c_master_bus_handle_t Look() noexcept {
  // The maker's firmware holds these pins while it sleeps, and a hold outlasts
  // a restart of the processor.
  gpio_hold_dis(kPinData);
  gpio_hold_dis(kPinClock);
  bus = NewBoardI2cBus(kPinData, kPinClock);
  if (bus == nullptr) {
    return nullptr;
  }
  bool metalio = LooksLikeMetalio4Plus();
  esp_rom_delay_us(2000);
  metalio = metalio && LooksLikeMetalio4Plus();
  if (!metalio || !expander.Start(bus, expanderAddress)) {
    // Not an E-Ink 4 Plus: release the pins.
    i2c_del_master_bus(bus);
    bus = nullptr;
    return nullptr;
  }
  KeepPinThroughSleep(kPinData);
  KeepPinThroughSleep(kPinClock);
  HoldPanelOff();
  SetCrashAction(&LowerPanelLinesInCrash);
  SelectUsbSerialJtag();
  return bus;
}

// Describes `line` of the expander's port 0 as the TPS65185 sees it.
const char* LineState(const Tca9555::Registers& registers, unsigned line) noexcept {
  if ((unsigned{registers[6]} & line) != 0) {
    return "an input (pulled up)";
  }
  return (unsigned{registers[2]} & line) != 0 ? "HIGH" : "low";
}

void SayExpander() noexcept {
  if (expanderFoundRead) {
    expander.Say(kBoard, "as found", expanderFound);
  } else {
    esp_rom_printf("Metalio 4 Plus: expander at 0x%02X: the first read failed\n", expanderAddress);
  }
  Tca9555::Registers now{};
  if (!expander.Read(now)) {
    esp_rom_printf("Metalio 4 Plus: expander: the read failed\n");
    return;
  }
  expander.Say(kBoard, "now", now);
  // While the TPS65185 sleeps, it leaves PWR_GOOD open, and the line reads
  // high, as on the T5.
  const bool asleep = (unsigned{now[6]} & kTpsWakeUp) == 0 && (unsigned{now[2]} & kTpsWakeUp) == 0;
  esp_rom_printf("Metalio 4 Plus: panel power: WAKEUP %s, PWRUP %s, VCOM_CTRL %s; PWR_GOOD reads %s%s\n",
                 LineState(now, kTpsWakeUp), LineState(now, kTpsPowerUp), LineState(now, kTpsVcomControl),
                 (unsigned{now[0]} & kPowerGood) != 0 ? "high" : "low",
                 asleep ? ", and the TPS65185 sleeps" : ", and the TPS65185 may be AWAKE");
}

void SayTouch() noexcept {
  std::uint8_t id = 0;
  std::uint8_t firmware = 0;
  // After a wake, the controller is still starting, and does not return its
  // chip ID yet (metalio4plus/touch_sleep.h).
  if (!Read(metalio4plus::kTouch, metalio4plus::kTouchChipId, &id, 1) ||
      !Read(metalio4plus::kTouch, kTouchFirmware, &firmware, 1)) {
    esp_rom_printf("Metalio 4 Plus: touch: no answer at 0x38, as while the controller starts\n");
    return;
  }
  esp_rom_printf("Metalio 4 Plus: touch: chip ID %02X%s, firmware %02X\n", id,
                 id == metalio4plus::kFt6336uId ? ", an FT6336U" : ", as while the controller starts", firmware);
}

void SayPower() noexcept {
  SayBattery(kBoard, Metalio4PlusPower());
  const SleepReport sleep = Metalio4PlusLastSleep();
  if (sleep.slept) {
    esp_rom_printf(
        "Metalio 4 Plus: the last sleep, which ended %lu starts ago, lasted %lu s%s, in which the chip woke "
        "%lu times; ",
        static_cast<unsigned long>(sleep.startsAgo), static_cast<unsigned long>(sleep.ms / 1000),
        sleep.onUsb ? " partly on USB power" : "", static_cast<unsigned long>(sleep.wakes));
    if (sleep.chargeKnown) {
      // The average current, from the charge that the battery lost, in the
      // gauge's whole mAh. USB power may have charged the battery meanwhile.
      const std::int32_t mah = std::int32_t{sleep.mahBefore} - std::int32_t{sleep.mahAfter};
      char average[48] = "";
      if (!sleep.onUsb && sleep.ms != 0 && mah >= 0) {
        const std::int64_t microamps = (std::int64_t{mah} * 3600000000LL) / std::int64_t{sleep.ms};
        (void)std::snprintf(average, sizeof(average), ", about %" PRId64 " uA", microamps);
      }
      esp_rom_printf("the battery went from %u to %u mAh%s\n", unsigned{sleep.mahBefore}, unsigned{sleep.mahAfter},
                     average);
    } else {
      esp_rom_printf("change in charge unavailable\n");
    }
    // The inputs that had changed at the wakes, with the names of those that
    // the board uses.
    char changed[200] = "";
    std::size_t length = 0;
    for (std::size_t input = 0; input < sleep.changes.size(); ++input) {
      if (sleep.changes[input] == 0 || length + 32 >= sizeof(changed)) {
        continue;
      }
      const unsigned port = input < 8 ? 0U : 1U;
      const auto bit = static_cast<unsigned>(input % 8);
      const char* name = input == 8    ? " (volume up)"
                         : input == 9  ? " (volume down)"
                         : input == 15 ? " (power)"
                         : input == 7  ? " (PWR_GOOD)"
                                       : "";
      length += static_cast<std::size_t>(std::snprintf(changed + length, sizeof(changed) - length, "%sP%u%u%s %u",
                                                       length == 0 ? "" : ", ", port, bit, name,
                                                       unsigned{sleep.changes[input]}));
    }
    esp_rom_printf("Metalio 4 Plus: in it, the inputs that changed as the chip woke: %s; none changed in %lu wakes\n",
                   length == 0 ? "none" : changed, static_cast<unsigned long>(sleep.unchanged));
    esp_rom_printf(
        "Metalio 4 Plus: in it, %lu light sleeps tried, %lu of them not slept; the last returned %ld and "
        "woke for causes %08lX\n",
        static_cast<unsigned long>(sleep.tries), static_cast<unsigned long>(sleep.failed),
        static_cast<long>(sleep.lastError), static_cast<unsigned long>(sleep.lastCauses));
    if (sleep.parked) {
      const ParkedBoard& park = sleep.park;
      const char* touch = park.touch == TouchPark::kAsleep         ? "in hibernation"
                          : park.touch == TouchPark::kNoAnswer     ? "NOT in hibernation: no answer after its reset"
                          : park.touch == TouchPark::kRefused      ? "NOT in hibernation: the command was refused"
                          : park.touch == TouchPark::kStillAnswers ? "NOT in hibernation: still answering after it"
                                                                   : "not tried";
      esp_rom_printf(
          "Metalio 4 Plus: in it, the port parked the board: the expander's lines %s; the touch controller %s (chip "
          "ID %u ms after a reset, 0 where none was needed; silent %u ms after the command)\n",
          park.linesLow ? "driven low" : "NOT driven low", touch, unsigned{park.touchUpMs}, unsigned{park.touchDownMs});
    }
  }
  const ChargerReport charger = Metalio4PlusCharger();
  if (!charger.ok) {
    esp_rom_printf("Metalio 4 Plus: charger: no answer at 0x6B\n");
    return;
  }
  esp_rom_printf("Metalio 4 Plus: charger: part %02X, status %02X: input %s; %s; %s\n", charger.part, charger.status,
                 ChargerInputName(charger.status), ChargerStateName(charger.status),
                 charger.setUp ? "set up as the maker's firmware sets it up" : "its setup failed");
}

// Logs a line only if the device's menu has no light.
void SayNoLight() noexcept {
  if (Metalio4PlusLight() == nullptr) {
    esp_rom_printf("Metalio 4 Plus: front light: %s\n",
                   BN_METALIO4PLUS_LIGHT != 0 ? "its PWM did not start" : "none, as this firmware was built");
  }
}

void SayBoot() noexcept {
  gpio_config_t config = {};
  config.pin_bit_mask = 1ULL << unsigned{std::to_underlying(kPinBoot)};
  config.mode = GPIO_MODE_INPUT;
  // The board has no pull-up on BOOT.
  config.pull_up_en = GPIO_PULLUP_ENABLE;
  if (gpio_config(&config) != ESP_OK) {
    esp_rom_printf("Metalio 4 Plus: BOOT key (GPIO61): cannot be read\n");
    return;
  }
  esp_rom_printf("Metalio 4 Plus: BOOT key (GPIO61) reads %s\n", gpio_get_level(kPinBoot) == 0 ? "low" : "high");
}

}  // namespace

const I2cBoard kMetalio4PlusBoard{I2cBoard::DetectOnce<Look, kPinData, kPinClock>};

bool SetMetalio4PlusPanelLines(unsigned lines) noexcept {
  if (!kMetalio4PlusBoard.Found()) {
    return false;
  }
  if ((lines & kTpsLines) != 0) {
    panelLinesHigh.store(true, std::memory_order_release);
  }
  const bool set = expander.Set(0, kTpsLines, lines);
  if (set && (lines & kTpsLines) == 0) {
    panelLinesHigh.store(false, std::memory_order_release);
  }
  return set;
}

bool SetMetalio4PlusMotor(bool on) noexcept {
  if (!kMetalio4PlusBoard.Found()) {
    return false;
  }
  // The park sets `parked` before it locks the expander to lower the motor's
  // line. If this function gets the lock after the park, it therefore sees the
  // flag. If it gets the lock first, the park then lowers the line again.
  const Tca9555::Lock lock(expander);
  if (on && parked.load(std::memory_order_acquire)) {
    return false;
  }
  return expander.SetPort(lock, 0, kMotor, on ? kMotor : 0);
}

void PulseMetalio4PlusOff() noexcept { expander.Pulse(1, kSwitchOffPulse, kSwitchOffPulses, kSwitchOffPulseMs); }

bool ReadMetalio4PlusKeys(std::uint8_t& inputs) noexcept {
  return kMetalio4PlusBoard.Found() && expander.Inputs(1, inputs);
}

ParkedBoard ParkMetalio4PlusForSleep() noexcept {
  // Sleep() calls this again after each wake that no hold of the power key
  // caused. Only the first call may save the expander's lines, because later
  // calls find them parked.
  if (!kMetalio4PlusBoard.Found()) {
    return parkedBoard;
  }
  if (parked.load(std::memory_order_acquire)) {
    panelParked = panelParked || LowerPanelLines();
    parkedBoard.linesLow = panelParked && othersParked;
    return parkedBoard;
  }
  parked.store(true, std::memory_order_release);
  parkedBoard = {};
  // Lower the TPS65185's lines first, whether or not the later steps succeed:
  // the panel must not keep its voltages through a sleep of days.
  panelParked = LowerPanelLines();
  metalio4plus::HibernateTouch(bus, expander, parkedBoard);
  {
    const Tca9555::Lock lock(expander);
    savedBeforeSleep =
        expander.ReadPort(lock, 0, linesBeforeSleep[0]) && expander.ReadPort(lock, 1, linesBeforeSleep[1]);
    // Clear the motor's and the TPS65185's lines in the saved state, so that
    // neither starts again when the board wakes.
    linesBeforeSleep[0].outputs = metalio4plus::OutputsAfterSleep(linesBeforeSleep[0].outputs);
    linesBeforeSleep[0].configuration = metalio4plus::ConfigurationAfterSleep(linesBeforeSleep[0].configuration);
    othersParked =
        savedBeforeSleep && expander.SetPort(lock, 0, kParkedLow[0], 0) && expander.SetPort(lock, 1, kParkedLow[1], 0);
  }
  parkedBoard.linesLow = panelParked && othersParked;
  HoldMetalio4PlusPanelLow();
  HoldMetalio4PlusCardLow();
  return parkedBoard;
}

bool UnparkMetalio4PlusAfterSleep() noexcept {
  if (!parked.load(std::memory_order_acquire)) {
    return true;
  }
  bool restored = true;
  {
    const Tca9555::Lock lock(expander);
    parked.store(false, std::memory_order_release);
    // If the park could not read the registers, it changed none of them.
    restored = !savedBeforeSleep || (expander.RestorePort(lock, 0, linesBeforeSleep[0]) &&
                                     expander.RestorePort(lock, 1, linesBeforeSleep[1]));
  }
  // Only a reset wakes the touch controller from hibernation. Do not wait for
  // the controller to start (metalio4plus/touch_sleep.h).
  const bool reset = metalio4plus::ResetTouch(expander);
  return reset && restored;
}

LightSleepTry LightSleepUntilExpanderChanges() noexcept {
  LightSleepTry tried;
  if (!kMetalio4PlusBoard.Found()) {
    return tried;
  }
  gpio_config_t config = {};
  config.pin_bit_mask = 1ULL << unsigned{std::to_underlying(kPinExpanderInterrupt)};
  config.mode = GPIO_MODE_INPUT;
  config.pull_up_en = GPIO_PULLUP_ENABLE;
  (void)gpio_config(&config);
  // Reading the inputs of both ports releases the line.
  std::uint16_t inputs = 0;
  bool high = false;
  for (int waited = 0; waited <= kWakeLineWaitMs && !high; waited += 20) {
    (void)expander.Inputs(inputs);
    high = gpio_get_level(kPinExpanderInterrupt) != 0;
    if (!high) {
      vTaskDelay(pdMS_TO_TICKS(20));
    }
  }
  tried.lineHigh = high;
  if (!high) {
    return tried;
  }
  tried.error = esp_sleep_enable_ext1_wakeup_io(1ULL << unsigned{std::to_underlying(kPinExpanderInterrupt)},
                                                ESP_EXT1_WAKEUP_ANY_LOW);
  if (tried.error != ESP_OK) {
    return tried;
  }
  tried.error = esp_light_sleep_start();
  tried.slept = tried.error == ESP_OK;
  // Read the keys immediately, while the key that woke the chip is still down.
  std::uint16_t after = 0;
  tried.keysRead = expander.Inputs(after);
  if (tried.keysRead) {
    tried.keys = static_cast<std::uint8_t>(unsigned{after} >> 8U);
    tried.changed = static_cast<std::uint16_t>(unsigned{inputs} ^ unsigned{after});
  }
  tried.causes = esp_sleep_get_wakeup_causes();
  (void)esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_EXT1);
  return tried;
}

void ConnectMetalio4PlusUsb(bool connect) noexcept {
  if (!kMetalio4PlusBoard.Found()) {
    return;
  }
  if (connect) {
    gpio_set_level(kPinUsbSwitch, 1);
    usb_serial_jtag_ll_phy_enable_pad(true);
  } else {
    usb_serial_jtag_ll_phy_enable_pad(false);
    gpio_set_level(kPinUsbSwitch, 0);
  }
}

void SayMetalio4PlusBoard() noexcept {
  if (!kMetalio4PlusBoard.Found()) {
    esp_rom_printf("Metalio 4 Plus: this is not an E-Ink 4 Plus (no TCA9555 and PCF8563 on GPIO 0 and 1)\n");
    return;
  }
  SayI2cAnswering(kBoard, bus);
  SayExpander();
  StartBoardClock(kBoard, bus);
  SayI2cMotion(kBoard, bus);
  SayTouch();
  SayPower();
  SayNoLight();
  SayBoot();
  SayPsram(kBoard);
}

const char* PortName() noexcept { return kMetalio4PlusBoard.Found() ? "metalio4plus" : "not a metalio4plus"; }

}  // namespace bn::hw
