#include "metalio4plus/board.h"

#include <driver/gpio.h>
#include <driver/i2c_master.h>
#include <esp_err.h>
#include <esp_rom_sys.h>
#include <esp_sleep.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <hal/usb_serial_jtag_ll.h>

#include <array>
#include <atomic>
#include <cinttypes>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <utility>

#include "core/power.h"
#include "esp32/bring_up.h"
#include "hw/platform.h"
#include "metalio4plus/power.h"

namespace bn::hw {

namespace {

constexpr gpio_num_t kPinData = GPIO_NUM_0;
constexpr gpio_num_t kPinClock = GPIO_NUM_1;
// The board's name, which the shared functions put at the start of each
// line they log (esp32/bring_up.h).
constexpr const char* kBoard = "Metalio 4 Plus";

// The expander's interrupt line, which it pulls low when any of its inputs
// changes until its inputs are read, as the maker's firmware has it.
constexpr gpio_num_t kPinExpanderInterrupt = GPIO_NUM_2;

// The lines of the expander's port 0 and port 1 that ParkMetalio4PlusForSleep()
// makes outputs at low (board.h): on port 0, the motor (P03), the amplifier
// (P04), the camera's and the screen's power (P05) and the audio's route
// (P06); on port 1, the pulses that switch the board off (P13), the power of
// the modem, Bluetooth and the amplifier (P14), and the clock's interrupt
// (P16). Each reads low on the device while it is an input.
constexpr std::array<unsigned, 2> kParkedLow = {0x78U, 0x58U};

// P13, on port 1, whose pulses switch the board off, and the pulses, as the
// maker's firmware sends them (PulseMetalio4PlusOff()).
constexpr unsigned kSwitchOffPulse = 0x08U;
constexpr int kSwitchOffPulses = 15;
constexpr TickType_t kSwitchOffPulseTicks = pdMS_TO_TICKS(100);

// P12, on port 1, which resets the touch controller, the modem and the
// camera, low to reset.
constexpr unsigned kSharedReset = 0x04U;

// The BOOT key, which the maker's firmware reads on GPIO61.
constexpr gpio_num_t kPinBoot = GPIO_NUM_61;

// The analog switch between the USB socket and the S31's two USB units, as
// the maker's firmware drives it: high connects the socket to the
// USB-Serial-JTAG unit, through which the console and flashing pass; low
// connects it to the high-speed unit, which the maker's firmware uses only
// to offer the card to a computer as a disk.
//
// While this line is high and no USB power reaches the board, the board
// leaves a voltage on the socket's VBUS. A computer's USB-C port supplies
// power only to a device whose VBUS starts at zero, so after an unplug the
// computer neither attaches the board nor powers it again, and the board
// stays on its battery until it restarts. A charger with a USB-A socket
// supplies power without that check, and charges it. So the firmware drives
// the line low, and turns off the USB-Serial-JTAG unit's pad, while the
// charger reports no USB power, and connects the socket again when power
// comes (ConnectMetalio4PlusUsb(), called by metalio4plus/power.cpp). On the
// device, turning off the pad alone let no computer attach in 45 seconds;
// driving this line low as well let a Mac attach within a second. Whether
// driving the line low alone would do has not been tried.
constexpr gpio_num_t kPinUsbSwitch = GPIO_NUM_36;

// The expander: a TCA9555, at the first of these addresses that answers,
// as the maker's firmware looks for it. Its registers come in pairs, port 0
// then port 1: the inputs, the outputs, the inputs' polarity, and the
// configuration (a bit set makes the line an input). A read continues into
// the next register only within a pair, as the PCA9535's does on the T5.
constexpr std::array<std::uint8_t, 8> kExpanderAddresses = {0x20, 0x24, 0x21, 0x22, 0x23, 0x25, 0x26, 0x27};
constexpr std::uint8_t kExpanderInputs = 0x00;
constexpr std::uint8_t kExpanderOutputs = 0x02;
constexpr std::uint8_t kExpanderPolarity = 0x04;
constexpr std::uint8_t kExpanderConfiguration = 0x06;

// The TPS65185's PWR_GOOD on the expander's port 0 (board.h): P07, an
// input.
constexpr unsigned kPowerGood = 0x80U;
// How long the TPS65185 gets between PWRUP falling and WAKEUP falling, as
// the maker's firmware waits.
constexpr TickType_t kBeforeSleep = pdMS_TO_TICKS(50);

// The clock: a PCF8563. Register 0x02 holds the seconds in BCD below its
// top bit.
constexpr std::uint8_t kClock = 0x51;
constexpr std::uint8_t kClockSeconds = 0x02;
// The motion sensor: an SC7A20H at either address, whose WHO_AM_I register
// is 0x0F. The maker's firmware knows four values of it: 0x11, 0x33, 0x32
// and 0x44.
constexpr std::array<std::uint8_t, 2> kMotionAddresses = {0x19, 0x18};
constexpr std::uint8_t kMotionWhoAmI = 0x0F;
// The touch controller: an FT6336U, whose chip ID (0x64 for an FT6336U) is
// in register 0xA3 and its firmware's version in 0xA6.
constexpr std::uint8_t kTouch = 0x38;
constexpr std::uint8_t kTouchChipId = 0xA3;
constexpr std::uint8_t kTouchFirmware = 0xA6;
constexpr std::uint8_t kFt6336uId = 0x64;
// Its power mode, which 3 puts into hibernation, from which only a reset
// wakes it (FocalTech's register map for the FT6x36 series, ID_G_PMODE).
constexpr std::uint8_t kTouchPowerMode = 0xA5;
constexpr std::uint8_t kTouchHibernate = 0x03;
// Its reset must last at least 5 ms (the FT6336U's datasheet, table 3-5).
// On the device, the controller acknowledged its address at once after a
// reset, but returned its chip ID only 1.58 s after it, and stopped
// answering 0.12 s after the command to hibernate. The firmware waits up to
// kTouchStartMs for the chip ID, and up to kTouchStopMs for the silence.
constexpr TickType_t kTouchResetTicks = pdMS_TO_TICKS(10);
constexpr std::int64_t kTouchStartMs = 2500;
constexpr std::int64_t kTouchStopMs = 300;
constexpr TickType_t kTouchLookTicks = pdMS_TO_TICKS(10);

// How many times RestorePort() tries to write a port back.
constexpr int kRestoreTries = 3;

// The lock that each change to the expander's lines holds from its read of a
// port to its write (board.h). None of the tasks that take it is an
// interrupt, and each holds it only for a few transfers on the bus. Look()
// makes it, before any task can change a line.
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
std::uint8_t expanderAddress = 0;
// The expander, once the board is detected.
i2c_master_dev_handle_t expander = nullptr;
// The expander's registers before the firmware changed them.
ExpanderRegisters expanderFound{};
bool expanderFoundRead = false;
// Its two ports' outputs and configuration before
// ParkMetalio4PlusForSleep() changed them, and what that did.
std::array<std::uint8_t, 2> outputsBeforeSleep{};
std::array<std::uint8_t, 2> configurationBeforeSleep{};
bool savedBeforeSleep = false;  // Both were read.
// Set by the power port's task, and read by the input's timer
// (SetMetalio4PlusMotor()).
std::atomic<bool> parked{false};
ParkedBoard parkedBoard;

bool AddDevice(std::uint8_t address, i2c_master_dev_handle_t& device) noexcept {
  return AddI2cPart(bus, address, device);
}

// Reads `count` bytes from register `reg` of the device at `address`.
bool Read(std::uint8_t address, std::uint8_t reg, std::uint8_t* out, std::size_t count) noexcept {
  return ReadI2cPart(bus, address, reg, out, count);
}

// Writes `value` to register `reg` of the device at `address`.
bool Write(std::uint8_t address, std::uint8_t reg, std::uint8_t value) noexcept {
  i2c_master_dev_handle_t device = nullptr;
  if (!AddDevice(address, device)) {
    return false;
  }
  const std::array<std::uint8_t, 2> bytes = {reg, value};
  const bool written = i2c_master_transmit(device, bytes.data(), bytes.size(), kBoardI2cTimeoutMs) == ESP_OK;
  i2c_master_bus_rm_device(device);
  return written;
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

// Finds the expander, and records its address, if one answers with a
// readable configuration.
bool ExpanderAnswers() noexcept {
  for (const std::uint8_t address : kExpanderAddresses) {
    std::array<std::uint8_t, 2> configuration{};
    if (Read(address, kExpanderConfiguration, configuration.data(), configuration.size())) {
      expanderAddress = address;
      return true;
    }
  }
  return false;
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

bool LooksLikeMetalio4Plus() noexcept { return ExpanderAnswers() && ClockAnswers(); }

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

// Writes back a port's configuration and then its outputs, as they were
// read before SetPort() changed them, and reads both back. The
// configuration goes first, so that a line that was an input stops driving
// before the outputs change, and never drives an output's old level. A
// write was lost once on the device, as the chip woke, so it tries up to
// kRestoreTries times. Call it with the expander's lock held (ExpanderHeld).
bool RestorePort(unsigned port, std::uint8_t outputs, std::uint8_t configuration) noexcept {
  const auto outputsRegister = static_cast<std::uint8_t>(kExpanderOutputs + port);
  const auto configurationRegister = static_cast<std::uint8_t>(kExpanderConfiguration + port);
  for (int tried = 0; tried < kRestoreTries; ++tried) {
    std::uint8_t outputsNow = 0;
    std::uint8_t configurationNow = 0;
    if (WriteExpander(configurationRegister, configuration) && WriteExpander(outputsRegister, outputs) &&
        ReadExpander(outputsRegister, &outputsNow, 1) && ReadExpander(configurationRegister, &configurationNow, 1) &&
        outputsNow == outputs && configurationNow == configuration) {
      return true;
    }
  }
  return false;
}

// Whether the touch controller answers with its chip ID.
bool TouchAnswers() noexcept {
  std::uint8_t id = 0;
  return Read(kTouch, kTouchChipId, &id, 1) && id == kFt6336uId;
}

std::uint16_t MsSince(std::int64_t fromUs) noexcept {
  return static_cast<std::uint16_t>((esp_timer_get_time() - fromUs) / 1000);
}

// Resets the touch controller with a pulse on P12, puts the line back as it
// was, and waits up to kTouchStartMs for the controller to return its chip
// ID. Returns whether it did, and sets `upMs` to how long after the pulse.
bool ResetTouch(std::uint16_t& upMs) noexcept {
  std::uint8_t outputs = 0;
  std::uint8_t configuration = 0;
  {
    const ExpanderHeld held;
    if (!ReadExpander(kExpanderOutputs + 1, &outputs, 1) ||
        !ReadExpander(kExpanderConfiguration + 1, &configuration, 1) || !SetPort(1, kSharedReset, 0)) {
      return false;
    }
  }
  vTaskDelay(kTouchResetTicks);
  {
    const ExpanderHeld held;
    if (!RestorePort(1, outputs, configuration)) {
      return false;
    }
  }
  const std::int64_t released = esp_timer_get_time();
  while (esp_timer_get_time() - released <= kTouchStartMs * 1000) {
    if (TouchAnswers()) {
      upMs = MsSince(released);
      return true;
    }
    vTaskDelay(kTouchLookTicks);
  }
  return false;
}

// Puts the touch controller into hibernation, and records in `park` how
// that went. A controller that does not return its chip ID, as one in
// hibernation would not, is reset first.
void HibernateTouch(ParkedBoard& park) noexcept {
  if (!TouchAnswers() && !ResetTouch(park.touchUpMs)) {
    park.touch = TouchPark::kNoAnswer;
    return;
  }
  if (!Write(kTouch, kTouchPowerMode, kTouchHibernate)) {
    park.touch = TouchPark::kRefused;
    return;
  }
  const std::int64_t commanded = esp_timer_get_time();
  park.touch = TouchPark::kStillAnswers;
  while (esp_timer_get_time() - commanded <= kTouchStopMs * 1000) {
    if (!TouchAnswers()) {
      park.touch = TouchPark::kAsleep;
      park.touchDownMs = MsSince(commanded);
      return;
    }
    vTaskDelay(kTouchLookTicks);
  }
}

// Puts the TPS65185 to sleep, and switches the motor off (board.h).
void HoldPanelOff() noexcept {
  expanderFoundRead = ReadExpander(expanderFound);
  // WAKEUP counts as high unless the expander drives it low: the TCA9555
  // pulls a line that is an input up.
  const unsigned outputs = expanderFound[2];
  const unsigned configuration = expanderFound[6];
  const bool awake = !expanderFoundRead || (configuration & kTpsWakeUp) != 0 || (outputs & kTpsWakeUp) != 0;
  {
    const ExpanderHeld held;
    (void)SetPort(0, kTpsVcomControl | kTpsPowerUp | kMotor, 0);
  }
  if (awake) {
    vTaskDelay(kBeforeSleep);
  }
  const ExpanderHeld held;
  // Lower the motor's line again in case the first transfer failed.
  (void)SetPort(0, kTpsWakeUp | kMotor, 0);
}

// Makes kPinUsbSwitch an output that connects the USB socket to the
// USB-Serial-JTAG unit. It sets the level before it enables the output, as
// the maker's firmware does, so that the line never drops low in between.
void SelectUsbSerialJtag() noexcept {
  gpio_hold_dis(kPinUsbSwitch);
  gpio_set_level(kPinUsbSwitch, 1);
  gpio_config_t config = {};
  config.pin_bit_mask = 1ULL << unsigned{std::to_underlying(kPinUsbSwitch)};
  config.mode = GPIO_MODE_OUTPUT;
  (void)gpio_config(&config);
  gpio_set_level(kPinUsbSwitch, 1);
}

void Look() noexcept {
  // The maker's firmware holds these pins while it sleeps, and a hold
  // outlasts a restart of the processor.
  gpio_hold_dis(kPinData);
  gpio_hold_dis(kPinClock);
  bus = NewBoardI2cBus(kPinData, kPinClock);
  if (bus == nullptr) {
    return;
  }
  expanderLock.Make();
  bool metalio = LooksLikeMetalio4Plus();
  esp_rom_delay_us(2000);
  metalio = metalio && LooksLikeMetalio4Plus();
  if (!metalio || !AddDevice(expanderAddress, expander)) {
    // Not an E-Ink 4 Plus: release the pins, and do nothing more with them.
    expander = nullptr;
    i2c_del_master_bus(bus);
    bus = nullptr;
    return;
  }
  HoldPanelOff();
  SelectUsbSerialJtag();
  found = true;
}

void SayExpanderRegisters(const char* when, const ExpanderRegisters& registers) noexcept {
  esp_rom_printf(
      "Metalio 4 Plus: expander at 0x%02X, %s: inputs %02X %02X, outputs %02X %02X, polarity %02X %02X, "
      "configuration %02X %02X\n",
      expanderAddress, when, registers[0], registers[1], registers[2], registers[3], registers[4], registers[5],
      registers[6], registers[7]);
}

// A line of the expander's port 0, as the TPS65185 sees it.
const char* LineState(const ExpanderRegisters& registers, unsigned line) noexcept {
  if ((unsigned{registers[6]} & line) != 0) {
    return "an input (pulled up)";
  }
  return (unsigned{registers[2]} & line) != 0 ? "HIGH" : "low";
}

void SayExpander() noexcept {
  if (expanderFoundRead) {
    SayExpanderRegisters("as found", expanderFound);
  } else {
    esp_rom_printf("Metalio 4 Plus: expander at 0x%02X: the first read failed\n", expanderAddress);
  }
  ExpanderRegisters now{};
  if (!ReadExpander(now)) {
    esp_rom_printf("Metalio 4 Plus: expander: the read failed\n");
    return;
  }
  SayExpanderRegisters("now", now);
  // While the TPS65185 sleeps, it leaves PWR_GOOD open, and the line reads
  // high, as on the T5.
  const bool asleep = (unsigned{now[6]} & kTpsWakeUp) == 0 && (unsigned{now[2]} & kTpsWakeUp) == 0;
  esp_rom_printf("Metalio 4 Plus: panel power: WAKEUP %s, PWRUP %s, VCOM_CTRL %s; PWR_GOOD reads %s%s\n",
                 LineState(now, kTpsWakeUp), LineState(now, kTpsPowerUp), LineState(now, kTpsVcomControl),
                 (unsigned{now[0]} & kPowerGood) != 0 ? "high" : "low",
                 asleep ? ", and the TPS65185 sleeps" : ", and the TPS65185 may be AWAKE");
}

void SayMotion() noexcept {
  for (const std::uint8_t address : kMotionAddresses) {
    std::uint8_t id = 0;
    if (Read(address, kMotionWhoAmI, &id, 1)) {
      esp_rom_printf("Metalio 4 Plus: motion sensor: at 0x%02X, WHO_AM_I %02X\n", address, id);
      return;
    }
  }
  esp_rom_printf("Metalio 4 Plus: motion sensor: no answer at 0x19 or 0x18\n");
}

void SayTouch() noexcept {
  std::uint8_t id = 0;
  std::uint8_t firmware = 0;
  if (!Read(kTouch, kTouchChipId, &id, 1) || !Read(kTouch, kTouchFirmware, &firmware, 1)) {
    esp_rom_printf("Metalio 4 Plus: touch: no answer at 0x38\n");
    return;
  }
  esp_rom_printf("Metalio 4 Plus: touch: chip ID %02X%s, firmware %02X\n", id, id == kFt6336uId ? ", an FT6336U" : "",
                 firmware);
}

void SayPower() noexcept {
  core::Power& power = Metalio4PlusPower();
  if (!power.Start()) {
    esp_rom_printf("Metalio 4 Plus: battery: the gauge does not answer\n");
  } else {
    const core::BatteryReading battery = power.Battery();
    const core::BatteryCurrent current = power.Current();
    if (battery.ok) {
      esp_rom_printf("Metalio 4 Plus: battery: %u mV", unsigned{battery.millivolts});
    } else {
      esp_rom_printf("Metalio 4 Plus: battery: voltage unavailable");
    }
    if (current.ok) {
      esp_rom_printf(", %d mA, %u of %u mAh (%u percent)\n", int{current.milliamps}, unsigned{current.remainingMah},
                     unsigned{current.fullMah}, unsigned{current.percent});
    } else {
      esp_rom_printf(", current and charge unavailable\n");
    }
  }
  const SleepReport sleep = Metalio4PlusLastSleep();
  if (sleep.slept) {
    esp_rom_printf(
        "Metalio 4 Plus: the last sleep, which ended %lu starts ago, lasted %lu s%s, in which the chip woke "
        "%lu times; ",
        static_cast<unsigned long>(sleep.startsAgo), static_cast<unsigned long>(sleep.ms / 1000),
        sleep.onUsb ? " partly on USB power" : "", static_cast<unsigned long>(sleep.wakes));
    if (sleep.chargeKnown) {
      // The charge it gave, at the gauge's resolution of 1 mAh, over the time
      // asleep, as an average in microamps. USB power can charge it meanwhile.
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
    // Which inputs the wakes found changed, by name where the board says.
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

void SayBoot() noexcept {
  gpio_config_t config = {};
  config.pin_bit_mask = 1ULL << unsigned{std::to_underlying(kPinBoot)};
  config.mode = GPIO_MODE_INPUT;
  // The board has no pull-up of its own on BOOT (metalio4plus/input.cpp).
  config.pull_up_en = GPIO_PULLUP_ENABLE;
  if (gpio_config(&config) != ESP_OK) {
    esp_rom_printf("Metalio 4 Plus: BOOT key (GPIO61): cannot be read\n");
    return;
  }
  esp_rom_printf("Metalio 4 Plus: BOOT key (GPIO61) reads %s\n", gpio_get_level(kPinBoot) == 0 ? "low" : "high");
}

}  // namespace

bool IsMetalio4Plus() noexcept {
  if (!looked.load(std::memory_order_acquire)) {
    Look();
    looked.store(true, std::memory_order_release);
  }
  return found;
}

i2c_master_bus_handle_t Metalio4PlusBus() noexcept { return IsMetalio4Plus() ? bus : nullptr; }

bool SetMetalio4PlusPanelLines(unsigned lines) noexcept {
  constexpr unsigned kLines = kTpsVcomControl | kTpsPowerUp | kTpsWakeUp;
  if (!IsMetalio4Plus()) {
    return false;
  }
  const ExpanderHeld held;
  return SetPort(0, kLines, lines);
}

bool SetMetalio4PlusMotor(bool on) noexcept {
  if (!IsMetalio4Plus()) {
    return false;
  }
  // The park sets `parked` before it takes the lock to drive the motor's
  // line low, so a change that holds the lock after that sees it.
  const ExpanderHeld held;
  if (on && parked.load(std::memory_order_acquire)) {
    return false;
  }
  return SetPort(0, kMotor, on ? kMotor : 0);
}

void PulseMetalio4PlusOff() noexcept {
  for (int pulse = 0; pulse < kSwitchOffPulses; ++pulse) {
    (void)SetPort(1, kSwitchOffPulse, kSwitchOffPulse);
    vTaskDelay(kSwitchOffPulseTicks);
    (void)SetPort(1, kSwitchOffPulse, 0);
    vTaskDelay(kSwitchOffPulseTicks);
  }
}

bool ReadMetalio4PlusKeys(std::uint8_t& inputs) noexcept {
  return IsMetalio4Plus() && ReadExpander(kExpanderInputs + 1, &inputs, 1);
}

ParkedBoard ParkMetalio4PlusForSleep() noexcept {
  // The sleep parks the board again after each wake that is not for the
  // power button: only the first park finds the board as it was.
  if (parked.load(std::memory_order_acquire) || !IsMetalio4Plus()) {
    return parkedBoard;
  }
  parked.store(true, std::memory_order_release);
  parkedBoard = {};
  HibernateTouch(parkedBoard);
  {
    const ExpanderHeld held;
    savedBeforeSleep =
        ReadExpander(kExpanderOutputs, outputsBeforeSleep.data(), outputsBeforeSleep.size()) &&
        ReadExpander(kExpanderConfiguration, configurationBeforeSleep.data(), configurationBeforeSleep.size());
    // A buzz under way when the board parks must not start again as the
    // board wakes.
    outputsBeforeSleep[0] = static_cast<std::uint8_t>(unsigned{outputsBeforeSleep[0]} & ~kMotor);
    parkedBoard.linesLow = savedBeforeSleep && SetPort(0, kParkedLow[0], 0) && SetPort(1, kParkedLow[1], 0);
  }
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
    const ExpanderHeld held;
    parked.store(false, std::memory_order_release);
    // Without a reading of the registers, the park changed none of them.
    restored = !savedBeforeSleep || (RestorePort(0, outputsBeforeSleep[0], configurationBeforeSleep[0]) &&
                                     RestorePort(1, outputsBeforeSleep[1], configurationBeforeSleep[1]));
  }
  // Only a reset wakes the touch controller from hibernation.
  std::uint16_t upMs = 0;
  const bool touch = ResetTouch(upMs);
  return touch && restored;
}

LightSleepTry LightSleepUntilExpanderChanges() noexcept {
  LightSleepTry tried;
  if (!IsMetalio4Plus()) {
    return tried;
  }
  gpio_config_t config = {};
  config.pin_bit_mask = 1ULL << unsigned{std::to_underlying(kPinExpanderInterrupt)};
  config.mode = GPIO_MODE_INPUT;
  config.pull_up_en = GPIO_PULLUP_ENABLE;
  (void)gpio_config(&config);
  // Reading both input registers releases the line.
  std::array<std::uint8_t, 2> inputs{};
  bool high = false;
  for (int waited = 0; waited <= kWakeLineWaitMs && !high; waited += 20) {
    (void)ReadExpander(kExpanderInputs, inputs.data(), inputs.size());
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
  // At once, while the key that woke the chip is still down.
  std::array<std::uint8_t, 2> after{};
  tried.keysRead = ReadExpander(kExpanderInputs, after.data(), after.size());
  if (tried.keysRead) {
    tried.keys = after[1];
    tried.changed = static_cast<std::uint16_t>((unsigned{inputs[0]} ^ unsigned{after[0]}) |
                                               ((unsigned{inputs[1]} ^ unsigned{after[1]}) << 8U));
  }
  tried.causes = esp_sleep_get_wakeup_causes();
  (void)esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_EXT1);
  return tried;
}

void ConnectMetalio4PlusUsb(bool connect) noexcept {
  if (!IsMetalio4Plus()) {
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
  if (!IsMetalio4Plus()) {
    esp_rom_printf("Metalio 4 Plus: this is not an E-Ink 4 Plus (no TCA9555 and PCF8563 on GPIO 0 and 1)\n");
    return;
  }
  SayI2cAnswering(kBoard, bus);
  SayExpander();
  SayI2cClock(kBoard, bus, kClock);
  SayMotion();
  SayTouch();
  SayPower();
  SayBoot();
  SayPsram(kBoard);
}

const char* DeviceFound() noexcept { return IsMetalio4Plus() ? "metalio4plus" : "not a metalio4plus"; }

}  // namespace bn::hw
