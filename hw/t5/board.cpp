#include "t5/board.h"

#include <driver/gpio.h>
#include <driver/i2c_master.h>
#include <esp_err.h>
#include <esp_heap_caps.h>
#include <esp_rom_sys.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>

#include "hw/platform.h"

namespace bn::hw {

namespace {

constexpr gpio_num_t kPinData = GPIO_NUM_39;
constexpr gpio_num_t kPinClock = GPIO_NUM_40;
constexpr std::uint32_t kClockHz = 400000;
// As on the X3 (xteink/board.cpp): a timeout shorter than FreeRTOS's tick
// is no time at all.
constexpr int kTimeoutMs = 20;

// The expander (TI's PCA9535): its registers, each a pair, for port 0 and
// port 1.
constexpr std::uint8_t kExpander = 0x20;
constexpr std::uint8_t kExpanderInput0 = 0x00;
constexpr std::uint8_t kExpanderOutput0 = 0x02;
constexpr std::uint8_t kExpanderPolarity0 = 0x04;
constexpr std::uint8_t kExpanderConfig0 = 0x06;
// Port 0: IO0_0 switches on the rail for a radio, which the Lite does not
// have; the rest are not connected. All stay as the expander starts them:
// inputs.
constexpr std::uint8_t kPort0Output = 0xFF;
constexpr std::uint8_t kPort0Config = 0xFF;
// Port 1: IO1_0 the panel's OE, IO1_1 its MODE, IO1_2 the user key (in),
// IO1_3 the power chip's PWRUP, IO1_4 its VCOM_CTRL, IO1_5 its WAKEUP,
// IO1_6 its PWR_GOOD (in), IO1_7 its INT (in). The outputs are all low,
// which keeps the power chip asleep: it generates no voltage and does not
// answer on I2C.
constexpr std::uint8_t kPort1Output = 0x00;
constexpr std::uint8_t kPort1Config = 0xC4;

// TI's BQ27220, as the X3 has. Its standard commands each read two bytes
// (SLUUBD4A, chapter 2), and the gauge answers them whether or not it is
// sealed.
constexpr std::uint8_t kGauge = 0x55;
constexpr std::uint8_t kGaugeTemperature = 0x06;    // Tenths of a kelvin.
constexpr std::uint8_t kGaugeVoltage = 0x08;        // Millivolts.
constexpr std::uint8_t kGaugeBatteryStatus = 0x0A;  // Flags (table 2-6).
constexpr std::uint8_t kGaugeCurrent = 0x0C;        // Milliamps, signed.
constexpr std::uint8_t kGaugeRemaining = 0x10;      // Milliamp hours.
constexpr std::uint8_t kGaugeFull = 0x12;           // Milliamp hours.
// Milliamp hours counted out of the battery, down while it charges, below
// zero once more has gone in than came out; cleared when the gauge counts
// the battery full. Signed (esp32/battery_gauge.h).
constexpr std::uint8_t kGaugeCountedOut = 0x22;
constexpr std::uint8_t kGaugeCycles = 0x2A;
constexpr std::uint8_t kGaugeCharge = 0x2C;     // Percent of the full charge.
constexpr std::uint8_t kGaugeHealth = 0x2E;     // The full charge as a percent of the design capacity.
constexpr std::uint8_t kGaugeOperation = 0x3A;  // Flags (table 2-7).
// The capacity that the gauge's settings give the battery. TI's default is
// 3,000 mAh; a board's maker sets the battery's own.
constexpr std::uint8_t kGaugeDesign = 0x3C;
// OperationStatus(): bits 2 and 1 are the access the gauge allows (3
// sealed, 2 unsealed, 1 full access), bit 5 that its initialization is
// complete.
constexpr unsigned kGaugeAccessShift = 1U;
constexpr unsigned kGaugeAccessMask = 0x3U;
constexpr unsigned kGaugeInitialized = 0x20U;

constexpr std::uint8_t kCharger = 0x6B;  // TI's BQ25896.
constexpr std::uint8_t kChargerStatus = 0x0B;
constexpr std::uint8_t kChargerPart = 0x14;  // Bits 5 to 3: the part, 000 for a BQ25896.

constexpr std::uint8_t kPowerChip = 0x68;                     // TI's TPS65185: no answer while asleep.
constexpr std::uint8_t kClock = 0x51;                         // A PCF8563, or a PCF85063.
constexpr std::array<std::uint8_t, 2> kTouch = {0x5D, 0x14};  // Goodix's GT911, at either.
constexpr std::uint16_t kTouchProduct = 0x8140;               // Four bytes of its name, in ASCII.

std::atomic<bool> looked{false};
bool found = false;
i2c_master_bus_handle_t bus = nullptr;
i2c_master_dev_handle_t expander = nullptr;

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

bool ReadWord(std::uint8_t address, std::uint8_t reg, std::uint16_t& value) noexcept {
  std::array<std::uint8_t, 2> bytes{};
  if (!Read(address, reg, bytes.data(), bytes.size())) {
    return false;
  }
  // Least significant first.
  value = static_cast<std::uint16_t>(static_cast<unsigned>(bytes[0]) | (static_cast<unsigned>(bytes[1]) << 8U));
  return true;
}

bool WriteExpander(std::uint8_t reg, std::uint8_t value) noexcept {
  const std::array<std::uint8_t, 2> bytes = {reg, value};
  return i2c_master_transmit(expander, bytes.data(), bytes.size(), kTimeoutMs) == ESP_OK;
}

// Whether the expander answers and its configuration registers can be read.
bool ExpanderAnswers() noexcept {
  std::array<std::uint8_t, 2> config{};
  return Read(kExpander, kExpanderConfig0, config.data(), config.size());
}

// Whether the gauge returns a battery's voltage, or its charge in percent.
bool GaugeAnswers() noexcept {
  std::uint16_t millivolts = 0;
  std::uint16_t percent = 0;
  return (ReadWord(kGauge, kGaugeVoltage, millivolts) && millivolts >= 2500 && millivolts <= 4500) ||
         (ReadWord(kGauge, kGaugeCharge, percent) && percent <= 100);
}

// Whether the charger reports that it is a BQ25896.
bool ChargerAnswers() noexcept {
  std::uint8_t part = 0xFF;
  return Read(kCharger, kChargerPart, &part, 1) && ((static_cast<unsigned>(part) >> 3U) & 0x7U) == 0;
}

bool LooksLikeT5() noexcept { return ExpanderAnswers() && (GaugeAnswers() || ChargerAnswers()); }

// Sets the expander's outputs to the state they keep while the panel is not
// in use.
bool HoldPanelOff() noexcept {
  return AddDevice(kExpander, expander) && WriteExpander(kExpanderPolarity0, 0x00) &&
         WriteExpander(kExpanderPolarity0 + 1, 0x00) && WriteExpander(kExpanderOutput0, kPort0Output) &&
         WriteExpander(kExpanderOutput0 + 1, kPort1Output) && WriteExpander(kExpanderConfig0, kPort0Config) &&
         WriteExpander(kExpanderConfig0 + 1, kPort1Config);
}

void Look() noexcept {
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
  bool t5 = LooksLikeT5();
  esp_rom_delay_us(2000);
  t5 = t5 && LooksLikeT5();
  if (!t5) {
    // Not a T5: release the pins, and do nothing more with them.
    i2c_del_master_bus(bus);
    bus = nullptr;
    return;
  }
  if (!HoldPanelOff()) {
    esp_rom_printf("T5: the expander rejected the settings for the panel's power chip\n");
  }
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
  esp_rom_printf("T5: devices answer on I2C at%s\n", length == 0 ? " no address" : line);
}

void SayExpander() noexcept {
  // A read from one of the expander's registers continues only into the
  // other register of its pair, so the code reads each pair separately.
  std::array<std::uint8_t, 8> registers{};
  for (std::size_t pair = 0; pair < registers.size(); pair += 2) {
    if (!Read(kExpander, static_cast<std::uint8_t>(kExpanderInput0 + pair), &registers[pair], 2)) {
      esp_rom_printf("T5: expander: the read failed\n");
      return;
    }
  }
  esp_rom_printf("T5: expander: in %02X %02X, out %02X %02X, inverted %02X %02X, inputs %02X %02X; the key %s\n",
                 registers[0], registers[1], registers[2], registers[3], registers[4], registers[5], registers[6],
                 registers[7], (registers[1] & 0x04U) == 0 ? "down" : "up");
}

void SayGauge() noexcept {
  std::uint16_t millivolts = 0;
  std::uint16_t percent = 0;
  std::uint16_t current = 0;
  std::uint16_t tenthsKelvin = 0;
  if (!ReadWord(kGauge, kGaugeVoltage, millivolts) || !ReadWord(kGauge, kGaugeCharge, percent) ||
      !ReadWord(kGauge, kGaugeCurrent, current) || !ReadWord(kGauge, kGaugeTemperature, tenthsKelvin)) {
    esp_rom_printf("T5: gauge: the read failed\n");
    return;
  }
  const int tenthsCelsius = static_cast<int>(tenthsKelvin) - 2732;
  esp_rom_printf("T5: gauge: %u percent, %u mV, %d mA, %d.%d C\n", static_cast<unsigned>(percent),
                 static_cast<unsigned>(millivolts), static_cast<int>(static_cast<std::int16_t>(current)),
                 tenthsCelsius / 10, (tenthsCelsius < 0 ? -tenthsCelsius : tenthsCelsius) % 10);
}

// What the gauge's settings say about the battery, and how much charge it
// has counted, so that a report shows whether the board's maker set the
// gauge up for this battery.
void SayGaugeSetup() noexcept {
  std::uint16_t design = 0;
  std::uint16_t full = 0;
  std::uint16_t remaining = 0;
  std::uint16_t countedOut = 0;
  std::uint16_t health = 0;
  std::uint16_t cycles = 0;
  std::uint16_t battery = 0;
  std::uint16_t operation = 0;
  if (!ReadWord(kGauge, kGaugeDesign, design) || !ReadWord(kGauge, kGaugeFull, full) ||
      !ReadWord(kGauge, kGaugeRemaining, remaining) || !ReadWord(kGauge, kGaugeCountedOut, countedOut) ||
      !ReadWord(kGauge, kGaugeHealth, health) || !ReadWord(kGauge, kGaugeCycles, cycles) ||
      !ReadWord(kGauge, kGaugeBatteryStatus, battery) || !ReadWord(kGauge, kGaugeOperation, operation)) {
    esp_rom_printf("T5: gauge: the read of its settings failed\n");
    return;
  }
  esp_rom_printf(
      "T5: gauge: design capacity %u mAh; full charge %u mAh, remaining %u mAh, counted out %d mAh, health %u "
      "percent, %u cycles\n",
      unsigned{design}, unsigned{full}, unsigned{remaining}, int{static_cast<std::int16_t>(countedOut)},
      unsigned{health}, unsigned{cycles});
  const unsigned access = (unsigned{operation} >> kGaugeAccessShift) & kGaugeAccessMask;
  const char* accessName = "access unknown";
  if (access == 3U) {
    accessName = "sealed";
  } else if (access == 2U) {
    accessName = "unsealed";
  } else if (access == 1U) {
    accessName = "full access";
  }
  esp_rom_printf("T5: gauge: battery status %04X, operation status %04X: %s, initialization %s\n", unsigned{battery},
                 unsigned{operation}, accessName,
                 (unsigned{operation} & kGaugeInitialized) != 0 ? "complete" : "not complete");
}

void SayCharger() noexcept {
  std::uint8_t part = 0;
  std::uint8_t status = 0;
  if (!Read(kCharger, kChargerPart, &part, 1) || !Read(kCharger, kChargerStatus, &status, 1)) {
    esp_rom_printf("T5: charger: the read failed\n");
    return;
  }
  const unsigned bits = part;
  // REG0B bits 4 and 3, CHRG_STAT (SLUSC76C, section 9.4.12).
  constexpr std::array<const char*, 4> kCharging = {"not charging", "precharging", "fast charging", "charge done"};
  esp_rom_printf("T5: charger: part %u, revision %u; status %02X: %s\n", (bits >> 3U) & 0x7U, bits & 0x3U, status,
                 kCharging[(unsigned{status} >> 3U) & 0x3U]);
}

void SayClock() noexcept {
  std::array<std::uint8_t, 16> registers{};
  if (!Read(kClock, 0x00, registers.data(), registers.size())) {
    esp_rom_printf("T5: clock: the read failed\n");
    return;
  }
  char line[64];
  std::size_t length = 0;
  for (const std::uint8_t value : registers) {
    length += static_cast<std::size_t>(std::snprintf(line + length, sizeof(line) - length, " %02X", value));
  }
  esp_rom_printf("T5: clock: registers 00 to 0F:%s\n", line);
}

void SayTouch() noexcept {
  for (const std::uint8_t address : kTouch) {
    i2c_master_dev_handle_t device = nullptr;
    if (!AddDevice(address, device)) {
      continue;
    }
    const std::array<std::uint8_t, 2> reg = {static_cast<std::uint8_t>(kTouchProduct >> 8U),
                                             static_cast<std::uint8_t>(kTouchProduct & 0xFFU)};
    std::array<std::uint8_t, 4> product{};
    const bool read = i2c_master_transmit_receive(device, reg.data(), reg.size(), product.data(), product.size(),
                                                  kTimeoutMs) == ESP_OK;
    i2c_master_bus_rm_device(device);
    if (read) {
      esp_rom_printf("T5: touch: at 0x%02X, product %02X %02X %02X %02X\n", address, product[0], product[1], product[2],
                     product[3]);
      return;
    }
  }
  esp_rom_printf("T5: touch: no answer at 0x5D or 0x14\n");
}

void SayPsram() noexcept {
  const std::size_t total = heap_caps_get_total_size(MALLOC_CAP_SPIRAM);
  if (total == 0) {
    esp_rom_printf("T5: PSRAM: none\n");
    return;
  }
  // A quarter of a megabyte written with a pattern and read back.
  constexpr std::size_t kTried = 256 * 1024;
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
  esp_rom_printf("T5: PSRAM: %u KB, %u KB free; 256 KB written and read back %s\n", static_cast<unsigned>(total / 1024),
                 static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024),
                 right ? "correctly" : "WRONG");
}

}  // namespace

bool IsT5() noexcept {
  if (!looked.load(std::memory_order_acquire)) {
    Look();
    looked.store(true, std::memory_order_release);
  }
  return found;
}

i2c_master_bus_handle_t T5Bus() noexcept { return IsT5() ? bus : nullptr; }

bool ReadT5Keys(std::uint8_t& port1) noexcept {
  if (!IsT5() || expander == nullptr) {
    return false;
  }
  const std::uint8_t reg = kExpanderInput0 + 1;
  return i2c_master_transmit_receive(expander, &reg, 1, &port1, 1, kTimeoutMs) == ESP_OK;
}

bool SetT5PanelOutputs(unsigned outputs) noexcept {
  if (!IsT5() || expander == nullptr) {
    return false;
  }
  return WriteExpander(kExpanderOutput0 + 1, static_cast<std::uint8_t>(outputs & kT5PanelOutputs));
}

void SayT5Board() noexcept {
  if (!IsT5()) {
    esp_rom_printf("T5: this is not a T5 (no expander at 0x20 with a gauge or charger beside it)\n");
    return;
  }
  SayAnswering();
  SayExpander();
  SayGauge();
  SayGaugeSetup();
  SayCharger();
  std::uint8_t ignored = 0;
  esp_rom_printf("T5: panel's power chip at 0x68: %s\n",
                 Read(kPowerChip, 0x00, &ignored, 1) ? "answers (it should be asleep)" : "asleep, as it should be");
  SayClock();
  SayTouch();
  SayPsram();
}

const char* DeviceFound() noexcept { return IsT5() ? "t5" : "not a t5"; }

}  // namespace bn::hw
