#include "t5/board.h"

#include <driver/gpio.h>
#include <driver/i2c_master.h>
#include <esp_err.h>
#include <esp_rom_sys.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

#include "esp32/bare_i2c_pins.h"
#include "esp32/board_clock.h"
#include "esp32/bring_up.h"
#include "esp32/crash_action.h"
#include "esp32/loop.h"
#include "hw/platform.h"
#include "parts/bare_i2c.h"
#include "parts/gt911.h"
#include "t5/detection.h"
#include "t5/expander_start.h"

namespace bn::hw {

namespace {

constexpr gpio_num_t kPinData = GPIO_NUM_39;
constexpr gpio_num_t kPinClock = GPIO_NUM_40;
// The board's name, which the shared functions put at the start of each
// line they log (esp32/bring_up.h).
constexpr const char* kBoard = "T5";

// The expander, whose registers and settings are in t5/expander_start.h.
using t5::kExpander;
using t5::kExpanderInput0;
using t5::kExpanderOutput0;

// TI's BQ27220, as the X3 has. Its standard commands each read two bytes
// (SLUUBD4A, chapter 2), and the gauge answers them whether or not it is
// sealed.
using t5::kGauge;
constexpr std::uint8_t kGaugeTemperature = 0x06;    // Tenths of a kelvin.
using t5::kGaugeVoltage;                            // Millivolts.
constexpr std::uint8_t kGaugeBatteryStatus = 0x0A;  // Flags (table 2-6).
constexpr std::uint8_t kGaugeCurrent = 0x0C;        // Milliamps, signed.
constexpr std::uint8_t kGaugeRemaining = 0x10;      // Milliamp hours.
constexpr std::uint8_t kGaugeFull = 0x12;           // Milliamp hours.
// Milliamp hours counted out of the battery, down while it charges, below
// zero once more has gone in than came out; cleared when the gauge counts
// the battery full. Signed (parts/bq27220.h).
constexpr std::uint8_t kGaugeCountedOut = 0x22;
constexpr std::uint8_t kGaugeCycles = 0x2A;
using t5::kGaugeCharge;                         // Percent of the full charge.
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

using t5::kCharger;  // TI's BQ25896.
constexpr std::uint8_t kChargerStatus = 0x0B;
using t5::kChargerPart;  // Bits 5 to 3: the part, 000 for a BQ25896.

constexpr std::uint8_t kPowerChip = 0x68;  // TI's TPS65185: no answer while asleep.

i2c_master_bus_handle_t bus = nullptr;
i2c_master_dev_handle_t expander = nullptr;
// Whether any of the panel's outputs may be high: set before a change raises
// one, and cleared once a change has lowered them all. A crash reads it, on
// either core.
std::atomic<bool> panelOutputsHigh{false};

bool AddDevice(std::uint8_t address, i2c_master_dev_handle_t& device) noexcept {
  return AddI2cPart(bus, address, device);
}

// Reads `count` bytes from register `reg` of the device at `address`.
bool Read(std::uint8_t address, std::uint8_t reg, std::uint8_t* out, std::size_t count) noexcept {
  return ReadI2cPart(bus, address, reg, out, count);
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
  return i2c_master_transmit(expander, bytes.data(), bytes.size(), kBoardI2cTimeoutMs) == ESP_OK;
}

void SayFailure(const t5::Detection& failure) noexcept {
  esp_rom_printf("T5: board check %u of 2 failed\n", failure.failedPass);
  const auto report = [](const char* name, const t5::Reading& reading) {
    if (reading.status != ESP_OK) {
      esp_rom_printf("T5: %s read failed (%s, 0x%X)\n", name, esp_err_to_name(reading.status),
                     static_cast<unsigned>(reading.status));
    } else {
      esp_rom_printf("T5: %s returned %u\n", name, reading.value);
    }
  };
  if (failure.expander.status != ESP_OK) {
    report("expander 0x20 configuration", failure.expander);
    return;
  }
  report("gauge 0x55 millivolts", failure.millivolts);
  report("gauge 0x55 percent", failure.percent);
  report("charger 0x6B part register", failure.charger);
}

// Sets the expander's outputs to the state they keep while the panel is not
// in use.
bool HoldPanelOff() noexcept {
  return AddDevice(kExpander, expander) && t5::HoldPanelOff(&WriteExpander, [] { esp_rom_delay_us(1000); });
}

// Lowers the panel's outputs in a crash (esp32/crash_action.h), if one may be
// high: the expander keeps them through the restart, and the panel would stay
// driven until the firmware starts again. One write lowers them all. The
// drivers (OE) and VCOM go off at once, and the power chip then takes its
// rails down in its own order, as whenever WAKEUP falls (parts/tps65185.h).
void LowerPanelOutputsInCrash() noexcept {
  if (!panelOutputsHigh.load(std::memory_order_acquire)) {
    return;
  }
  constexpr std::uint8_t kWholePort = 0xFF;  // The port's only outputs are the panel's.
  BareI2cPins pins(kPinData, kPinClock);
  (void)BareI2c(pins).LowerLines(kExpander, kExpanderOutput0 + 1, kWholePort);
}

i2c_master_bus_handle_t Look() noexcept {
  bus = NewBoardI2cBus(kPinData, kPinClock);
  if (bus == nullptr) {
    esp_rom_printf("T5: cannot create the I2C bus\n");
    return nullptr;
  }
  const auto result = t5::Detect([](std::uint8_t address, std::uint8_t reg, std::uint8_t* bytes,
                                    unsigned count) { return ReadI2cPartStatus(bus, address, reg, bytes, count); },
                                 [] { esp_rom_delay_us(2000); });
  if (result.failedPass != 0) {
    // The identity is uncertain. Release the pins before reporting it.
    i2c_del_master_bus(bus);
    bus = nullptr;
    SayFailure(result);
    return nullptr;
  }
  if (!HoldPanelOff()) {
    esp_rom_printf("T5: the expander rejected the settings for the panel's power chip\n");
  }
  SetCrashAction(&LowerPanelOutputsInCrash);
  // The bus rests with both lines high, partly by the chip's own pull-ups,
  // which light sleep would switch off. A line that then sank would look to
  // the parts on the bus like the start of a transfer.
  KeepPinThroughSleep(kPinData);
  KeepPinThroughSleep(kPinClock);
  return bus;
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

void SayTouch() noexcept {
  for (const std::uint8_t address : kT5TouchAddresses) {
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
      esp_rom_printf("T5: touch: at 0x%02X, product %02X %02X %02X %02X\n", address, product[0], product[1], product[2],
                     product[3]);
      return;
    }
  }
  esp_rom_printf("T5: touch: no answer at 0x5D or 0x14\n");
}

}  // namespace

const I2cBoard kT5Board{I2cBoard::DetectOnce<Look, kPinData, kPinClock>};

bool ReadT5Keys(std::uint8_t& port1) noexcept {
  if (!kT5Board.Found() || expander == nullptr) {
    return false;
  }
  const std::uint8_t reg = kExpanderInput0 + 1;
  return i2c_master_transmit_receive(expander, &reg, 1, &port1, 1, kBoardI2cTimeoutMs) == ESP_OK;
}

bool SetT5PanelOutputs(unsigned outputs) noexcept {
  if (!kT5Board.Found() || expander == nullptr) {
    return false;
  }
  const auto levels = static_cast<std::uint8_t>(outputs & kT5PanelOutputs);
  if (levels != 0) {
    panelOutputsHigh.store(true, std::memory_order_release);
  }
  const bool set = WriteExpander(kExpanderOutput0 + 1, levels);
  if (set && levels == 0) {
    panelOutputsHigh.store(false, std::memory_order_release);
  }
  return set;
}

void SayT5Board() noexcept {
  if (!kT5Board.Found()) {
    esp_rom_printf("T5: board not identified\n");
    return;
  }
  SayI2cAnswering(kBoard, bus);
  SayExpander();
  SayGauge();
  SayGaugeSetup();
  SayCharger();
  std::uint8_t ignored = 0;
  esp_rom_printf("T5: panel's power chip at 0x68: %s\n",
                 Read(kPowerChip, 0x00, &ignored, 1) ? "answers (it should be asleep)" : "asleep, as it should be");
  StartBoardClock(kBoard, bus);
  SayTouch();
  SayPsram(kBoard);
}

const char* PortName() noexcept { return kT5Board.Found() ? "t5" : "not a t5"; }

}  // namespace bn::hw
