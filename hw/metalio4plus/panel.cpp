#include "metalio4plus/panel.h"

#include <driver/gpio.h>
#include <driver/i2c_master.h>
#include <esp_err.h>
#include <esp_rom_sys.h>
#include <esp_timer.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <utility>

#include "core/display.h"
#include "esp32/bring_up.h"
#include "metalio4plus/board.h"
#include "s3panel/panel_supply.h"

namespace bn::hw {

namespace {

constexpr S3PanelPins kPins{
    .data = {GPIO_NUM_8, GPIO_NUM_9, GPIO_NUM_10, GPIO_NUM_11, GPIO_NUM_12, GPIO_NUM_13, GPIO_NUM_14, GPIO_NUM_15},
    .sourceClock = GPIO_NUM_16,
    .sourceStart = GPIO_NUM_4,
    .dataOrCommand = GPIO_NUM_39,
    .latch = GPIO_NUM_17,
    .gateClock = GPIO_NUM_40,
    .gateStart = GPIO_NUM_35,
};

// The panel's lines that the processor sets directly (panel.h).
constexpr gpio_num_t kPinOutputEnable = GPIO_NUM_18;  // XOE.
constexpr gpio_num_t kPinMode = GPIO_NUM_19;
constexpr gpio_num_t kPinBorder = GPIO_NUM_37;

// The TPS65185 on I2C, and its registers, as on the T5 (t5/panel_power.cpp).
constexpr std::uint8_t kChip = 0x68;
constexpr std::uint8_t kEnable = 0x01;
constexpr std::uint8_t kVcom1 = 0x03;  // VCOM's low eight bits, in 10 mV.
constexpr std::uint8_t kVcom2 = 0x04;  // VCOM's ninth bit, and the bits the firmware never sets.
constexpr std::uint8_t kInterrupts1 = 0x07;
constexpr std::uint8_t kInterrupts2 = 0x08;
constexpr std::uint8_t kPowerGood = 0x0F;
constexpr std::uint8_t kRevision = 0x10;
constexpr std::uint8_t kEnableAll = 0x3F;   // ENABLE: V3P3_EN and every rail's.
constexpr unsigned kVcom2Kept = 0x1EU;      // AVG and the unused bits; ACQ, PROG and HiZ cleared.
constexpr unsigned kEveryRailGood = 0xFAU;  // VB, VDDH, VN, VPOS, VEE and VNEG.
constexpr std::array<std::uint8_t, 4> kRevisions = {0x45, 0x55, 0x65, 0x66};

// The timeout for each wait, as on the T5.
constexpr std::uint64_t kWakeUs = 50'000;
constexpr std::uint64_t kRailsUpUs = 200'000;
constexpr std::uint64_t kRailsDownUs = 400'000;
constexpr std::uint32_t kPollUs = 1'000;
// XOE falls at least 12 us before the rails go down (panel.h).
constexpr std::uint32_t kDriversOffUs = 20;

// Calls `each` with every pin of the panel's, those of its bus and those the
// processor sets directly.
template <typename Each>
void ForEachPin(Each each) noexcept {
  for (const gpio_num_t pin : kPins.data) {
    each(pin);
  }
  for (const gpio_num_t pin : {kPins.sourceClock, kPins.sourceStart, kPins.dataOrCommand, kPins.latch, kPins.gateClock,
                               kPins.gateStart, kPinOutputEnable, kPinMode, kPinBorder}) {
    each(pin);
  }
}

std::uint64_t Now() noexcept { return static_cast<std::uint64_t>(esp_timer_get_time()); }

constexpr unsigned Bits(std::uint8_t value) noexcept { return value; }

// The TPS65185 as a refresh uses it (panel.h).
class Metalio4PlusPanelSupply final : public PanelSupply {
 public:
  [[nodiscard]] bool Up() noexcept override {
    ReleaseHolds();
    HoldControlsLow();
    if (!AddChip()) {
      return Fail("adding the TPS65185 to the bus");
    }
    // Wake the chip with its rails off, so that its I2C answers.
    if (!SetMetalio4PlusPanelLines(kTpsWakeUp)) {
      return Fail("WAKEUP");
    }
    // Reads the chip's revision until it is one of a TPS65185's. On the
    // device, one wake in about 200 answered with another byte at first, so
    // a byte that is no revision is read again until the chip has had its
    // time to wake.
    std::uint8_t revision = 0;
    bool answered = false;
    const std::uint64_t woke = Now();
    for (;;) {
      if (Read(kRevision, revision)) {
        answered = true;
        if (std::ranges::contains(kRevisions, revision)) {
          break;
        }
      }
      if (Now() - woke > kWakeUs) {
        if (answered) {
          esp_rom_printf("Metalio 4 Plus: panel power: the chip at 0x68 gives revision %02X\n", revision);
        }
        return Fail(answered ? "waking: not a TPS65185" : "waking: no answer at 0x68");
      }
      esp_rom_delay_us(kPollUs);
    }
    // VCOM, in nine bits of 10 mV steps.
    const unsigned steps = (unsigned{kMetalio4PlusVcomMv} + 5U) / 10U;
    std::uint8_t vcom2 = 0;
    if (!Write(kVcom1, static_cast<std::uint8_t>(steps & 0xFFU)) || !Read(kVcom2, vcom2) ||
        !Write(kVcom2, static_cast<std::uint8_t>((Bits(vcom2) & kVcom2Kept) | ((steps >> 8U) & 1U)))) {
      return Fail("setting VCOM");
    }
    if (!said_) {
      said_ = true;
      esp_rom_printf("Metalio 4 Plus: panel power: TPS65185 revision %02X, VCOM %u mV below 0\n", revision,
                     unsigned{kMetalio4PlusVcomMv});
    }
    // Bring up the rails with a rising edge on PWRUP, and switch on the
    // panel's 3.3 V and every rail's own enable, as on the T5 and as the
    // maker's firmware does on this board.
    if (!SetMetalio4PlusPanelLines(kTpsWakeUp | kTpsPowerUp)) {
      return Fail("PWRUP");
    }
    const std::uint64_t raised = Now();
    if (!Write(kEnable, kEnableAll)) {
      return Fail("switching on the rails and the panel's 3.3 V");
    }
    std::uint8_t good = 0;
    while (!Read(kPowerGood, good) || (Bits(good) & kEveryRailGood) != kEveryRailGood) {
      if (Now() - raised > kRailsUpUs) {
        return Fail("the rails did not come up");
      }
      esp_rom_delay_us(kPollUs);
    }
    if (!SetMetalio4PlusPanelLines(kTpsWakeUp | kTpsPowerUp | kTpsVcomControl)) {
      return Fail("VCOM_CTRL");
    }
    esp_rom_delay_us(kPollUs);
    return true;
  }

  [[nodiscard]] bool Drive() noexcept override {
    gpio_set_level(kPinOutputEnable, 1);
    gpio_set_level(kPinMode, 1);
    return true;
  }

  void StopDriving() noexcept override {
    gpio_set_level(kPinMode, 0);
    gpio_set_level(kPinOutputEnable, 0);
    esp_rom_delay_us(kDriversOffUs);
  }

  void Down() noexcept override {
    HoldControlsLow();
    // Switch off VCOM, then the rails, which go down in the chip's fixed
    // order.
    (void)SetMetalio4PlusPanelLines(kTpsWakeUp | kTpsPowerUp);
    (void)SetMetalio4PlusPanelLines(kTpsWakeUp);
    const std::uint64_t lowered = Now();
    std::uint8_t good = kEveryRailGood;
    while (Now() - lowered <= kRailsDownUs) {
      if (Read(kPowerGood, good) && (Bits(good) & kEveryRailGood) == 0) {
        break;
      }
      esp_rom_delay_us(kPollUs);
    }
    // Put the chip to sleep, whatever the rails reported: asleep, it
    // switches everything off itself.
    if (!SetMetalio4PlusPanelLines(0)) {
      esp_rom_delay_us(kPollUs);
      (void)SetMetalio4PlusPanelLines(0);
    }
  }

 private:
  // The maker's firmware and this firmware's sleep (board.h,
  // HoldMetalio4PlusPanelLow()) hold the panel's pins low, and a hold
  // outlasts a restart of the processor: a held pin keeps its level whatever
  // the bus drives.
  static void ReleaseHolds() noexcept {
    ForEachPin([](gpio_num_t pin) { gpio_hold_dis(pin); });
  }

  // XOE, MODE and the border, as outputs held low.
  static void HoldControlsLow() noexcept {
    gpio_config_t config = {};
    config.pin_bit_mask = (1ULL << unsigned{std::to_underlying(kPinOutputEnable)}) |
                          (1ULL << unsigned{std::to_underlying(kPinMode)}) |
                          (1ULL << unsigned{std::to_underlying(kPinBorder)});
    config.mode = GPIO_MODE_OUTPUT;
    gpio_set_level(kPinOutputEnable, 0);
    gpio_set_level(kPinMode, 0);
    gpio_set_level(kPinBorder, 0);
    (void)ConfigurePinsAgain(config);
    gpio_set_level(kPinOutputEnable, 0);
    gpio_set_level(kPinMode, 0);
    gpio_set_level(kPinBorder, 0);
  }

  bool AddChip() noexcept {
    if (chip_ != nullptr) {
      return true;
    }
    i2c_master_bus_handle_t bus = Metalio4PlusBus();
    if (bus == nullptr) {
      return false;
    }
    i2c_device_config_t config = {};
    config.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    config.device_address = kChip;
    config.scl_speed_hz = kBoardI2cHz;
    if (i2c_master_bus_add_device(bus, &config, &chip_) != ESP_OK) {
      chip_ = nullptr;
      return false;
    }
    return true;
  }

  bool Read(std::uint8_t reg, std::uint8_t& value) noexcept {
    return chip_ != nullptr && i2c_master_transmit_receive(chip_, &reg, 1, &value, 1, kBoardI2cTimeoutMs) == ESP_OK;
  }

  bool Write(std::uint8_t reg, std::uint8_t value) noexcept {
    const std::array<std::uint8_t, 2> bytes = {reg, value};
    return chip_ != nullptr && i2c_master_transmit(chip_, bytes.data(), bytes.size(), kBoardI2cTimeoutMs) == ESP_OK;
  }

  // Logs the step that failed, with the chip's fault flags, switches
  // everything off again, and returns false.
  bool Fail(const char* step) noexcept {
    std::uint8_t faults1 = 0;
    std::uint8_t faults2 = 0;
    (void)Read(kInterrupts1, faults1);
    (void)Read(kInterrupts2, faults2);
    esp_rom_printf("Metalio 4 Plus: panel power failed: %s (INT1 %02X, INT2 %02X)\n", step, faults1, faults2);
    Down();
    return false;
  }

  i2c_master_dev_handle_t chip_ = nullptr;
  bool said_ = false;
};

}  // namespace

void HoldMetalio4PlusPanelLow() noexcept {
  // Each pin becomes an ordinary output, which takes it from the bus, at
  // low before it drives.
  ForEachPin([](gpio_num_t pin) {
    gpio_set_level(pin, 0);
    gpio_set_direction(pin, GPIO_MODE_OUTPUT);
    gpio_set_level(pin, 0);
    gpio_hold_en(pin);
  });
}

S3PanelController& Metalio4PlusPanel() noexcept {
  static Metalio4PlusPanelSupply supply;
  // How the panel lies in the board is to be confirmed at first light: a
  // quarter-turn clockwise is a guess.
  static S3PanelController instance(
      supply, kPins, kE0470a14af,
      {.found = &IsMetalio4Plus, .turn = core::PanelTurn::kClockwise, .taskName = "bn_metalio_panel"});
  return instance;
}

}  // namespace bn::hw
