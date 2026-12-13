#include "metalio4plus/board.h"

#include <driver/gpio.h>
#include <driver/i2c_master.h>
#include <esp_err.h>
#include <esp_heap_caps.h>
#include <esp_rom_sys.h>
#include <esp_sleep.h>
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

#include "core/power.h"
#include "hw/platform.h"
#include "metalio4plus/power.h"

namespace bn::hw {

namespace {

constexpr gpio_num_t kPinData = GPIO_NUM_0;
constexpr gpio_num_t kPinClock = GPIO_NUM_1;
constexpr std::uint32_t kClockHz = 400000;
// As on the T5 (t5/board.cpp): a timeout shorter than FreeRTOS's tick is no
// time at all.
constexpr int kTimeoutMs = 20;

// The expander's interrupt line, which it pulls low when any of its inputs
// changes until its inputs are read, as the maker's firmware has it.
constexpr gpio_num_t kPinExpanderInterrupt = GPIO_NUM_2;

// The lines of the expander's port 0 and port 1 that ParkMetalio4PlusForSleep()
// switches off: the camera's and the screen's power (P05), and the power of
// the modem, Bluetooth and the amplifier (P14).
constexpr unsigned kCameraScreenPower = 0x20U;  // P05.
constexpr unsigned kRadioPower = 0x10U;         // P14.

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
// Its two ports' outputs before ParkMetalio4PlusForSleep() changed them.
std::array<std::uint8_t, 2> outputsBeforeSleep{};
bool parked = false;

bool AddDevice(std::uint8_t address, i2c_master_dev_handle_t& device) noexcept {
  i2c_device_config_t config = {};
  config.dev_addr_length = I2C_ADDR_BIT_LEN_7;
  config.device_address = address;
  config.scl_speed_hz = kClockHz;
  return i2c_master_bus_add_device(bus, &config, &device) == ESP_OK;
}

// Reads `count` bytes from register `reg` of the device at `address`.
bool Read(std::uint8_t address, std::uint8_t reg, std::uint8_t* out, std::size_t count) noexcept {
  i2c_master_dev_handle_t device = nullptr;
  if (!AddDevice(address, device)) {
    return false;
  }
  const bool read = i2c_master_transmit_receive(device, &reg, 1, out, count, kTimeoutMs) == ESP_OK;
  i2c_master_bus_rm_device(device);
  return read;
}

bool ReadExpander(std::uint8_t reg, std::uint8_t* out, std::size_t count) noexcept {
  return expander != nullptr && i2c_master_transmit_receive(expander, &reg, 1, out, count, kTimeoutMs) == ESP_OK;
}

bool WriteExpander(std::uint8_t reg, std::uint8_t value) noexcept {
  const std::array<std::uint8_t, 2> bytes = {reg, value};
  return expander != nullptr && i2c_master_transmit(expander, bytes.data(), bytes.size(), kTimeoutMs) == ESP_OK;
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

// Makes the lines in `mask` of the expander's port 0 outputs at the levels
// that `levels` gives them, and leaves its other lines as they are. It
// writes the outputs before the configuration, so that a line that was an
// input never drives a level it should not.
bool SetPortZero(unsigned mask, unsigned levels) noexcept {
  std::uint8_t outputs = 0;
  std::uint8_t configuration = 0;
  if (!ReadExpander(kExpanderOutputs, &outputs, 1) || !ReadExpander(kExpanderConfiguration, &configuration, 1)) {
    return false;
  }
  const unsigned wanted = (unsigned{outputs} & ~mask) | (levels & mask);
  return WriteExpander(kExpanderOutputs, static_cast<std::uint8_t>(wanted)) &&
         ((unsigned{configuration} & mask) == 0 ||
          WriteExpander(kExpanderConfiguration, static_cast<std::uint8_t>(unsigned{configuration} & ~mask)));
}

// Puts the TPS65185 to sleep (board.h).
void HoldPanelOff() noexcept {
  expanderFoundRead = ReadExpander(expanderFound);
  // WAKEUP counts as high unless the expander drives it low: the TCA9555
  // pulls a line that is an input up.
  const unsigned outputs = expanderFound[2];
  const unsigned configuration = expanderFound[6];
  const bool awake = !expanderFoundRead || (configuration & kTpsWakeUp) != 0 || (outputs & kTpsWakeUp) != 0;
  (void)SetPortZero(kTpsVcomControl | kTpsPowerUp, 0);
  if (awake) {
    vTaskDelay(kBeforeSleep);
  }
  (void)SetPortZero(kTpsWakeUp, 0);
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
  i2c_master_bus_config_t config = {};
  config.i2c_port = I2C_NUM_0;
  config.sda_io_num = kPinData;
  config.scl_io_num = kPinClock;
  config.clk_source = I2C_CLK_SRC_DEFAULT;
  config.glitch_ignore_cnt = 7;
  config.flags.enable_internal_pullup = true;
  if (i2c_new_master_bus(&config, &bus) != ESP_OK) {
    bus = nullptr;
    return;
  }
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

void SayAnswering() noexcept {
  char line[160];
  std::size_t length = 0;
  for (std::uint8_t address = 0x08; address < 0x78; ++address) {
    if (i2c_master_probe(bus, address, kTimeoutMs) == ESP_OK && length + 6 < sizeof(line)) {
      length += static_cast<std::size_t>(std::snprintf(line + length, sizeof(line) - length, " 0x%02X", address));
    }
  }
  line[length] = '\0';
  esp_rom_printf("Metalio 4 Plus: devices answer on I2C at%s\n", length == 0 ? " no address" : line);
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

void SayClock() noexcept {
  std::array<std::uint8_t, 16> registers{};
  if (!Read(kClock, 0x00, registers.data(), registers.size())) {
    esp_rom_printf("Metalio 4 Plus: clock: the read failed\n");
    return;
  }
  char line[64];
  std::size_t length = 0;
  for (const std::uint8_t value : registers) {
    length += static_cast<std::size_t>(std::snprintf(line + length, sizeof(line) - length, " %02X", value));
  }
  esp_rom_printf("Metalio 4 Plus: clock: registers 00 to 0F:%s\n", line);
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
    esp_rom_printf("Metalio 4 Plus: battery: %u mV, %d mA, %u of %u mAh (%u percent)\n", unsigned{battery.millivolts},
                   int{current.milliamps}, unsigned{current.remainingMah}, unsigned{current.fullMah},
                   unsigned{current.percent});
  }
  const SleepReport sleep = Metalio4PlusLastSleep();
  if (sleep.slept) {
    // The charge it gave, at the gauge's resolution of 1 mAh, over the time
    // asleep, as an average in microamps; none where USB power charged the
    // battery meanwhile.
    const std::int32_t mah = std::int32_t{sleep.mahBefore} - std::int32_t{sleep.mahAfter};
    char average[48] = "";
    if (!sleep.onUsb && sleep.ms != 0 && mah >= 0) {
      const std::int64_t microamps = (std::int64_t{mah} * 3600000000LL) / std::int64_t{sleep.ms};
      (void)std::snprintf(average, sizeof(average), ", about %" PRId64 " uA", microamps);
    }
    esp_rom_printf(
        "Metalio 4 Plus: the last sleep, which ended %lu starts ago, lasted %lu s%s, in which the chip woke "
        "%lu times; the battery went from %u to %u mAh%s\n",
        static_cast<unsigned long>(sleep.startsAgo), static_cast<unsigned long>(sleep.ms / 1000),
        sleep.onUsb ? " partly on USB power" : "", static_cast<unsigned long>(sleep.wakes), unsigned{sleep.mahBefore},
        unsigned{sleep.mahAfter}, average);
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

void SayPsram() noexcept {
  const std::size_t total = heap_caps_get_total_size(MALLOC_CAP_SPIRAM);
  if (total == 0) {
    esp_rom_printf("Metalio 4 Plus: PSRAM: none\n");
    return;
  }
  // A quarter of a megabyte written with a pattern and read back.
  constexpr std::size_t kTried = 262144;
  auto* bytes = static_cast<std::uint8_t*>(heap_caps_malloc(kTried, MALLOC_CAP_SPIRAM));
  bool right = bytes != nullptr;
  if (right) {
    for (std::size_t i = 0; i < kTried; ++i) {
      bytes[i] = static_cast<std::uint8_t>((i * 31U) ^ (i >> 8U));
    }
    for (std::size_t i = 0; i < kTried && right; ++i) {
      right = bytes[i] == static_cast<std::uint8_t>((i * 31U) ^ (i >> 8U));
    }
    heap_caps_free(bytes);
  }
  esp_rom_printf("Metalio 4 Plus: PSRAM: %u KB, %u KB free; 256 KB written and read back %s\n",
                 static_cast<unsigned>(total / 1024),
                 static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024),
                 right ? "correctly" : "WRONG");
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
  return IsMetalio4Plus() && SetPortZero(kLines, lines);
}

bool ReadMetalio4PlusKeys(std::uint8_t& inputs) noexcept {
  return IsMetalio4Plus() && ReadExpander(kExpanderInputs + 1, &inputs, 1);
}

bool ParkMetalio4PlusForSleep() noexcept {
  std::array<std::uint8_t, 2> outputs{};
  if (!IsMetalio4Plus() || !ReadExpander(kExpanderOutputs, outputs.data(), outputs.size())) {
    return false;
  }
  // The sleep parks the board again after each wake that is not for the
  // power button: only the first park finds the outputs as they were.
  if (!parked) {
    outputsBeforeSleep = outputs;
    parked = true;
  }
  // A line that is an input stays as it is: its output register drives
  // nothing.
  const bool cut =
      WriteExpander(kExpanderOutputs, static_cast<std::uint8_t>(unsigned{outputs[0]} & ~kCameraScreenPower)) &&
      WriteExpander(kExpanderOutputs + 1, static_cast<std::uint8_t>(unsigned{outputs[1]} & ~kRadioPower));
  HoldMetalio4PlusCardLow();
  return cut;
}

bool UnparkMetalio4PlusAfterSleep() noexcept {
  if (!parked) {
    return true;
  }
  parked = false;
  return WriteExpander(kExpanderOutputs, outputsBeforeSleep[0]) &&
         WriteExpander(kExpanderOutputs + 1, outputsBeforeSleep[1]);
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
  SayAnswering();
  SayExpander();
  SayClock();
  SayMotion();
  SayTouch();
  SayPower();
  SayBoot();
  SayPsram();
}

const char* DeviceFound() noexcept { return IsMetalio4Plus() ? "metalio4plus" : "not a metalio4plus"; }

}  // namespace bn::hw
