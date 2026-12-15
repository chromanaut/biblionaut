#include "t5/panel_power.h"

#include <driver/i2c_master.h>
#include <esp_err.h>
#include <esp_rom_sys.h>
#include <esp_timer.h>

#include <algorithm>
#include <array>
#include <cstdint>

#include "esp32/bring_up.h"
#include "t5/board.h"

namespace bn::hw {

namespace {

constexpr std::uint8_t kChip = 0x68;

constexpr std::uint8_t kTemperature = 0x00;  // TMST_VALUE, degrees, signed.
constexpr std::uint8_t kEnable = 0x01;
constexpr std::uint8_t kVcom1 = 0x03;  // VCOM's low eight bits, in 10 mV.
constexpr std::uint8_t kVcom2 = 0x04;  // VCOM's ninth bit, and the bits the firmware never sets.
constexpr std::uint8_t kInterrupts1 = 0x07;
constexpr std::uint8_t kInterrupts2 = 0x08;
constexpr std::uint8_t kThermistor = 0x0D;  // TMST1.
constexpr std::uint8_t kPowerGood = 0x0F;
constexpr std::uint8_t kRevision = 0x10;

constexpr std::uint8_t kEnableAll = 0x3F;       // ENABLE: V3P3_EN and every rail's.
constexpr unsigned kVcom2Kept = 0x1EU;          // AVG and the unused bits; ACQ, PROG and HiZ cleared.
constexpr unsigned kVcomHigh = 0x01U;           // VCOM2's VCOM[8].
constexpr unsigned kVcomAcquire = 0x80U;        // VCOM2's ACQ: measure the kick-back voltage.
constexpr unsigned kVcomFloat = 0x20U;          // VCOM2's HiZ.
constexpr unsigned kVcomAverageEight = 0x18U;   // VCOM2's AVG: eight conversions.
constexpr unsigned kVcomAcquired = 0x02U;       // INT1's ACQC.
constexpr std::uint8_t kReadThermistor = 0x80;  // TMST1's READ_THERM.
constexpr unsigned kEndOfConversion = 0x01U;    // INT2's EOC.
constexpr unsigned kEveryRailGood = 0xFAU;      // VB, VDDH, VN, VPOS, VEE and VNEG.

// A register's value as unsigned, for masking.
constexpr unsigned Bits(std::uint8_t value) noexcept { return value; }
constexpr std::array<std::uint8_t, 4> kRevisions = {0x45, 0x55, 0x65, 0x66};

// The timeout for each wait. The rails come up in four steps of about 6 ms
// after the boost converters; they go down in four, and the negative
// converter stays up 100 ms afterward to discharge them.
constexpr std::uint64_t kWakeUs = 50'000;
constexpr std::uint64_t kConversionUs = 20'000;
constexpr std::uint64_t kRailsUpUs = 200'000;
constexpr std::uint64_t kRailsDownUs = 400'000;
constexpr std::uint32_t kPollUs = 1'000;

std::uint64_t Now() noexcept { return static_cast<std::uint64_t>(esp_timer_get_time()); }

}  // namespace

bool T5PanelPower::Read(std::uint8_t reg, std::uint8_t& value) noexcept {
  return chip_ != nullptr && i2c_master_transmit_receive(chip_, &reg, 1, &value, 1, kBoardI2cTimeoutMs) == ESP_OK;
}

bool T5PanelPower::Write(std::uint8_t reg, std::uint8_t value) noexcept {
  const std::array<std::uint8_t, 2> bytes = {reg, value};
  return chip_ != nullptr && i2c_master_transmit(chip_, bytes.data(), bytes.size(), kBoardI2cTimeoutMs) == ESP_OK;
}

bool T5PanelPower::SetOutputs(unsigned outputs) noexcept {
  if (!SetT5PanelOutputs(outputs)) {
    return false;
  }
  outputs_ = outputs;
  return true;
}

bool T5PanelPower::Fail(PanelPowerReport& report, const char* step) noexcept {
  report.failed = step;
  (void)Read(kInterrupts1, report.faults1);
  (void)Read(kInterrupts2, report.faults2);
  PanelPowerReport down;
  Down(down);
  return false;
}

bool T5PanelPower::Up(PanelPowerReport& report) noexcept { return Up(report, true); }

bool T5PanelPower::UpToMeasureVcom(PanelPowerReport& report) noexcept {
  if (!Up(report, false)) {
    return false;
  }
  std::uint8_t vcom2 = 0;
  if (!Read(kVcom2, vcom2) ||
      !Write(kVcom2, static_cast<std::uint8_t>((Bits(vcom2) & (kVcom2Kept | kVcomHigh) & ~kVcomAverageEight) |
                                               kVcomFloat | kVcomAverageEight))) {
    return Fail(report, "letting VCOM float");
  }
  floating_ = true;
  return true;
}

bool T5PanelPower::StartVcomMeasurement() noexcept {
  std::uint8_t flags = 0;
  std::uint8_t vcom2 = 0;
  // Read INT1 first, which clears it, so that ACQC belongs to this
  // measurement.
  return floating_ && Read(kInterrupts1, flags) && Read(kVcom2, vcom2) &&
         Write(kVcom2, static_cast<std::uint8_t>((Bits(vcom2) & (kVcom2Kept | kVcomHigh)) | kVcomFloat |
                                                 kVcomAverageEight | kVcomAcquire));
}

bool T5PanelPower::VcomMeasured(bool& done, std::uint16_t& mv) noexcept {
  done = false;
  std::uint8_t flags = 0;
  if (!floating_ || !Read(kInterrupts1, flags)) {
    return false;
  }
  if ((Bits(flags) & kVcomAcquired) == 0) {
    return true;
  }
  std::uint8_t low = 0;
  std::uint8_t high = 0;
  if (!Read(kVcom1, low) || !Read(kVcom2, high)) {
    return false;
  }
  mv = static_cast<std::uint16_t>((((Bits(high) & kVcomHigh) << 8U) | Bits(low)) * 10U);
  done = true;
  return true;
}

bool T5PanelPower::Up(PanelPowerReport& report, bool driveVcom) noexcept {
  report = {};
  if (up_) {
    return true;
  }
  i2c_master_bus_handle_t bus = T5Bus();
  if (bus == nullptr) {
    report.failed = "not a T5";
    return false;
  }
  if (chip_ == nullptr) {
    i2c_device_config_t config = {};
    config.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    config.device_address = kChip;
    config.scl_speed_hz = kBoardI2cHz;
    if (i2c_master_bus_add_device(bus, &config, &chip_) != ESP_OK) {
      chip_ = nullptr;
      report.failed = "adding the chip to the bus";
      return false;
    }
  }

  // Wake the chip with nothing powered, so that its I2C answers.
  if (!SetOutputs(kT5Wakeup)) {
    return Fail(report, "WAKEUP");
  }
  // Read the chip's revision until it is one of a TPS65185's. On the E-Ink 4
  // Plus, a chip of the same kind sometimes answers with another byte just
  // after it wakes (metalio4plus/panel.cpp), so a byte that is no revision
  // is read again until the chip has had its time to wake.
  bool answered = false;
  const std::uint64_t woke = Now();
  for (;;) {
    if (Read(kRevision, report.revision)) {
      answered = true;
      if (std::ranges::contains(kRevisions, report.revision)) {
        break;
      }
    }
    if (Now() - woke > kWakeUs) {
      return Fail(report, answered ? "waking: not a TPS65185" : "waking: no answer at 0x68");
    }
    esp_rom_delay_us(kPollUs);
  }

  // VCOM, in nine bits of 10 mV steps.
  const unsigned steps = (static_cast<unsigned>(vcomMv_) + 5U) / 10U;
  std::uint8_t vcom2 = 0;
  if (steps > 0x1FFU || !Write(kVcom1, static_cast<std::uint8_t>(steps & 0xFFU)) || !Read(kVcom2, vcom2) ||
      !Write(kVcom2, static_cast<std::uint8_t>((Bits(vcom2) & kVcom2Kept) | ((steps >> 8U) & 1U)))) {
    return Fail(report, "setting VCOM");
  }
  std::uint8_t low = 0;
  std::uint8_t high = 0;
  if (!Read(kVcom1, low) || !Read(kVcom2, high)) {
    return Fail(report, "reading VCOM back");
  }
  report.vcomMv = static_cast<std::uint16_t>((((Bits(high) & 1U) << 8U) | Bits(low)) * 10U);

  // The panel's temperature, on which a refresh's timing may depend. The
  // code requests a conversion and waits for INT2's end of conversion,
  // which is latched (TMST1's CONV_END reads 1 before a conversion has
  // begun as well as after it). It reads INT2 first, which clears it.
  std::uint8_t flags = 0;
  if (Read(kInterrupts2, flags) && Write(kThermistor, kReadThermistor)) {
    const std::uint64_t asked = Now();
    flags = 0;
    while (Read(kInterrupts2, flags) && (Bits(flags) & kEndOfConversion) == 0 && Now() - asked < kConversionUs) {
      esp_rom_delay_us(kPollUs);
    }
    std::uint8_t degrees = 0;
    if ((Bits(flags) & kEndOfConversion) != 0 && Read(kTemperature, degrees)) {
      // Degrees, in two's complement.
      report.temperatureC = degrees < 0x80 ? static_cast<int>(degrees) : static_cast<int>(degrees) - 256;
      report.temperatureRead = true;
    }
  }

  // Bring up the rails with a rising edge on PWRUP; then switch on the
  // panel's 3.3 V and every rail's own enable at once, as LilyGo's code and
  // the T5S3-Reader do on this board.
  if (!SetOutputs(kT5Wakeup | kT5PowerUp)) {
    return Fail(report, "PWRUP");
  }
  const std::uint64_t raised = Now();
  if (!Write(kEnable, kEnableAll)) {
    return Fail(report, "switching on the rails and the panel's 3.3 V");
  }
  while (!Read(kPowerGood, report.powerGood) || (Bits(report.powerGood) & kEveryRailGood) != kEveryRailGood) {
    if (Now() - raised > kRailsUpUs) {
      return Fail(report, "the rails did not come up");
    }
    esp_rom_delay_us(kPollUs);
  }
  report.railsUpUs = static_cast<std::uint32_t>(Now() - raised);

  // Drive VCOM, unless it is to be measured.
  if (driveVcom) {
    if (!SetOutputs(kT5Wakeup | kT5PowerUp | kT5VcomControl)) {
      return Fail(report, "VCOM_CTRL");
    }
    esp_rom_delay_us(kPollUs);
  }
  up_ = true;
  return true;
}

bool T5PanelPower::SetOutputEnable(bool high) noexcept {
  if (!up_) {
    return false;
  }
  return SetOutputs(high ? (outputs_ | kT5OutputEnable) : (outputs_ & ~kT5OutputEnable));
}

bool T5PanelPower::SetMode(bool high) noexcept {
  if (!up_) {
    return false;
  }
  return SetOutputs(high ? (outputs_ | kT5Mode) : (outputs_ & ~kT5Mode));
}

bool T5PanelPower::Down(PanelPowerReport& report) noexcept {
  up_ = false;
  // Switch off the drivers and VCOM first, then the rails, which go down in
  // the chip's fixed order.
  (void)SetOutputs(outputs_ & (kT5Wakeup | kT5PowerUp));
  (void)SetOutputs(kT5Wakeup);
  const std::uint64_t lowered = Now();
  bool down = false;
  while (Now() - lowered <= kRailsDownUs) {
    if (Read(kPowerGood, report.powerGood) && (Bits(report.powerGood) & kEveryRailGood) == 0) {
      down = true;
      break;
    }
    esp_rom_delay_us(kPollUs);
  }
  report.railsDownUs = static_cast<std::uint32_t>(Now() - lowered);
  // Stop VCOM floating, as the datasheet's calibration procedure ends.
  if (floating_) {
    std::uint8_t vcom2 = 0;
    if (Read(kVcom2, vcom2)) {
      (void)Write(kVcom2, static_cast<std::uint8_t>(Bits(vcom2) & (kVcom2Kept | kVcomHigh)));
    }
    floating_ = false;
  }
  // Put the chip to sleep, whatever the rails reported: asleep, it switches
  // everything off itself, including the panel's 3.3 V.
  if (!SetOutputs(0)) {
    esp_rom_delay_us(kPollUs);
    (void)SetOutputs(0);
  }
  if (!down && report.failed == nullptr) {
    report.failed = "the rails were not seen to go down";
  }
  return down;
}

}  // namespace bn::hw
