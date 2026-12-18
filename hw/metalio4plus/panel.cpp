#include "metalio4plus/panel.h"

#include <driver/gpio.h>
#include <driver/i2c_master.h>
#include <esp_err.h>
#include <esp_heap_caps.h>
#include <esp_rom_sys.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>

#include "core/display.h"
#include "esp32/bring_up.h"
#include "hw/drive_codes.h"
#include "hw/frame_clock.h"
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
constexpr unsigned kVcomHigh = 0x01U;       // VCOM2's VCOM[8].
constexpr unsigned kVcomAcquire = 0x80U;    // VCOM2's ACQ: measure the kick-back voltage.
constexpr unsigned kVcomFloat = 0x20U;      // VCOM2's HiZ.
constexpr unsigned kVcomAverage = 0x18U;    // VCOM2's AVG: eight conversions.
constexpr unsigned kVcomAcquired = 0x02U;   // INT1's ACQC.
constexpr unsigned kEveryRailGood = 0xFAU;  // VB, VDDH, VN, VPOS, VEE and VNEG.
constexpr std::array<std::uint8_t, 4> kRevisions = {0x45, 0x55, 0x65, 0x66};

// The timeout for each wait, as on the T5.
constexpr std::uint64_t kWakeUs = 50'000;
constexpr std::uint64_t kRailsUpUs = 200'000;
constexpr std::uint64_t kRailsDownUs = 400'000;
constexpr std::uint32_t kPollUs = 1'000;
// XOE falls at least 12 us before the rails go down (panel.h).
constexpr std::uint32_t kDriversOffUs = 20;

// The measurement of VCOM (MeasureMetalio4PlusVcom()). On the T5, whose
// VCOM line has 4.7 uF on it, the floating line took about 22 s to settle.
// What this board has on its line is not known, so the line floats for
// longer, and the readings show whether that was long enough. As on the T5,
// a result counts only if the last three readings are within 10 mV of each
// other and between 0.5 and 3 V.
constexpr std::uint64_t kVcomFloatUs = 45'000'000;
constexpr std::uint64_t kVcomFirstReadingUs = 100'000;
constexpr std::uint64_t kVcomReadingEveryUs = 1'000'000;
constexpr std::size_t kVcomSettledReadings = 3;
constexpr unsigned kVcomSettledMv = 10;
constexpr unsigned kVcomLeastMv = 500;
constexpr unsigned kVcomMostMv = 3000;
constexpr TickType_t kKeyLookTicks = pdMS_TO_TICKS(20);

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
  [[nodiscard]] bool Up() noexcept override { return Up(true); }

  // Brings the rails up, and drives VCOM unless it is to be measured
  // (UpToMeasureVcom()).
  [[nodiscard]] bool Up(bool driveVcom) noexcept {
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
    if (driveVcom) {
      if (!SetMetalio4PlusPanelLines(kTpsWakeUp | kTpsPowerUp | kTpsVcomControl)) {
        return Fail("VCOM_CTRL");
      }
      esp_rom_delay_us(kPollUs);
    }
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
    // Stop VCOM floating, as the datasheet's calibration procedure ends.
    if (floating_) {
      std::uint8_t vcom2 = 0;
      if (Read(kVcom2, vcom2)) {
        (void)Write(kVcom2, static_cast<std::uint8_t>(Bits(vcom2) & (kVcom2Kept | kVcomHigh)));
      }
      floating_ = false;
    }
    // Put the chip to sleep, whatever the rails reported: asleep, it
    // switches everything off itself.
    if (!SetMetalio4PlusPanelLines(0)) {
      esp_rom_delay_us(kPollUs);
      (void)SetMetalio4PlusPanelLines(0);
    }
  }

  // VCOM measured by the chip (its datasheet, 8.3.7.1), as on the T5
  // (t5/panel_power.h). UpToMeasureVcom() brings the rails up with VCOM
  // floating. Then, while frames that drive no pixel scan the panel, the
  // caller starts the chip's measurement and asks whether it is done. The
  // code never sets VCOM2's PROG, which would store the result in the chip
  // for good. Down() ends the measurement.
  [[nodiscard]] bool UpToMeasureVcom() noexcept {
    if (!Up(false)) {
      return false;
    }
    floating_ = true;
    std::uint8_t vcom2 = 0;
    if (!Read(kVcom2, vcom2) || !Write(kVcom2, static_cast<std::uint8_t>((Bits(vcom2) & (kVcom2Kept | kVcomHigh)) |
                                                                         kVcomFloat | kVcomAverage))) {
      return Fail("letting VCOM float");
    }
    return true;
  }

  [[nodiscard]] bool StartVcomMeasurement() noexcept {
    std::uint8_t flags = 0;
    std::uint8_t vcom2 = 0;
    // Reads INT1 first, which clears it, so that ACQC belongs to this
    // measurement.
    return floating_ && Read(kInterrupts1, flags) && Read(kVcom2, vcom2) &&
           Write(kVcom2, static_cast<std::uint8_t>((Bits(vcom2) & (kVcom2Kept | kVcomHigh)) | kVcomFloat |
                                                   kVcomAverage | kVcomAcquire));
  }

  // Sets `done` to whether the measurement has finished, and `mv` to its
  // result in millivolts below 0 if it has. Returns false if the chip could
  // not be read.
  [[nodiscard]] bool VcomMeasured(bool& done, unsigned& mv) noexcept {
    done = false;
    std::uint8_t flags = 0;
    std::uint8_t low = 0;
    std::uint8_t high = 0;
    if (!floating_ || !Read(kInterrupts1, flags)) {
      return false;
    }
    if ((Bits(flags) & kVcomAcquired) == 0) {
      return true;
    }
    if (!Read(kVcom1, low) || !Read(kVcom2, high)) {
      return false;
    }
    mv = (((Bits(high) & kVcomHigh) << 8U) | Bits(low)) * 10U;
    done = true;
    return true;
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
  bool floating_ = false;  // VCOM is floating, to be measured.
};

// The panel's one supply, which the display driver and the measurement of
// VCOM share. The measurement runs before the application starts the driver.
Metalio4PlusPanelSupply& Supply() noexcept {
  static Metalio4PlusPanelSupply instance;
  return instance;
}

// A frame that drives no pixel. The codes it is sent with already drive
// nothing, so it makes none.
class NoDriveRows final : public FrameRows {
 public:
  void Row(std::uint16_t /*row*/, std::span<std::uint8_t> /*codes*/) noexcept override {}
};

// The readings of the floating VCOM, as many as fit in kVcomFloatUs.
struct VcomReadings {
  std::array<unsigned, (kVcomFloatUs / kVcomReadingEveryUs) + 1> mv{};
  std::size_t count = 0;
};

// Sends frames that drive nothing for kVcomFloatUs, with the rails up and
// VCOM floating, and takes a reading each second. Returns false if the chip
// stopped answering. `idle` is a row of codes that drive nothing, which
// serves for every row, because NoDriveRows changes none.
bool FloatAndRead(Metalio4PlusPanelSupply& supply, S3PanelBus& bus, std::span<std::uint8_t> idle,
                  VcomReadings& readings) noexcept {
  NoDriveRows rows;
  bool measuring = false;
  const std::uint64_t began = Now();
  while (Now() - began < kVcomFloatUs) {
    (void)ClockFrame(bus, rows, kE0470a14af.rows, idle, idle, idle, kE0470a14af.timing);
    // Lets the idle task run, so that the watchdog does not fire.
    vTaskDelay(1);
    const std::uint64_t floated = Now() - began;
    if (measuring) {
      bool done = false;
      unsigned mv = 0;
      if (!supply.VcomMeasured(done, mv)) {
        return false;
      }
      if (done) {
        esp_rom_printf("Metalio 4 Plus: VCOM after %u ms floating: -%u mV\n", static_cast<unsigned>(floated / 1000),
                       mv);
        readings.mv[readings.count] = mv;
        ++readings.count;
        measuring = false;
      }
    } else if (readings.count < readings.mv.size() &&
               floated >= (readings.count == 0 ? kVcomFirstReadingUs : readings.count * kVcomReadingEveryUs)) {
      if (!supply.StartVcomMeasurement()) {
        return false;
      }
      measuring = true;
    }
  }
  return true;
}

// Waits for a volume key or the power key to be pressed and released, and
// returns whether it was a volume key.
bool VolumeKeyPressed() noexcept {
  constexpr unsigned kVolume = kKeyVolumeUp | kKeyVolumeDown;
  for (;;) {
    std::uint8_t keys = 0xFF;
    if (ReadMetalio4PlusKeys(keys) && (Bits(keys) & (kVolume | kKeyPower)) != (kVolume | kKeyPower)) {
      const bool volume = (Bits(keys) & kVolume) != kVolume;
      while (!ReadMetalio4PlusKeys(keys) || (Bits(keys) & (kVolume | kKeyPower)) != (kVolume | kKeyPower)) {
        vTaskDelay(kKeyLookTicks);
      }
      return volume;
    }
    vTaskDelay(kKeyLookTicks);
  }
}

}  // namespace

void MeasureMetalio4PlusVcom() noexcept {
  if (!IsMetalio4Plus()) {
    return;
  }
  esp_rom_printf(
      "Metalio 4 Plus: a volume key measures the panel's VCOM: the rails come up with VCOM floating, and frames that "
      "drive no pixel scan the panel for %u seconds. The power key skips it.\n",
      static_cast<unsigned>(kVcomFloatUs / 1'000'000));
  if (!VolumeKeyPressed()) {
    esp_rom_printf("Metalio 4 Plus: VCOM not measured; the application starts\n");
    return;
  }
  auto* row =
      static_cast<std::uint8_t*>(heap_caps_malloc(kE0470a14af.SentBytes(), MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL));
  if (row == nullptr) {
    esp_rom_printf("Metalio 4 Plus: VCOM not measured: no memory for a row\n");
    return;
  }
  const std::span<std::uint8_t> idle(row, kE0470a14af.SentBytes());
  std::fill(idle.begin(), idle.end(), DriveByte(Drive::kNone));
  Metalio4PlusPanelSupply& supply = Supply();
  S3PanelBus bus(kPins, kE0470a14af);
  VcomReadings readings;
  bool measured = false;
  if (supply.UpToMeasureVcom()) {
    measured = bus.Start(kE0470a14af.clockHz, S3PanelBus::InterruptCore::kOther) && supply.Drive() &&
               FloatAndRead(supply, bus, idle, readings);
    supply.StopDriving();
    bus.Stop();
    supply.Down();
  }
  heap_caps_free(row);
  if (!measured || readings.count < kVcomSettledReadings) {
    esp_rom_printf("Metalio 4 Plus: VCOM measurement FAILED after %u readings\n",
                   static_cast<unsigned>(readings.count));
    return;
  }
  std::array<unsigned, kVcomSettledReadings> last{};
  std::copy_n(readings.mv.begin() + static_cast<std::ptrdiff_t>(readings.count - last.size()), last.size(),
              last.begin());
  std::sort(last.begin(), last.end());
  const unsigned middle = last[last.size() / 2];
  if (last.back() - last.front() > kVcomSettledMv || middle < kVcomLeastMv || middle > kVcomMostMv) {
    esp_rom_printf(
        "Metalio 4 Plus: VCOM did not settle, or settled outside the range of a panel's VCOM: the last readings run "
        "from -%u to -%u mV\n",
        last.front(), last.back());
    return;
  }
  esp_rom_printf("Metalio 4 Plus: VCOM settled at -%u mV; this build drives the panel with -%u mV\n", middle,
                 unsigned{kMetalio4PlusVcomMv});
}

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
  // The panel lies in the board a quarter-turn clockwise, as in the T5 and
  // the PaperS3 (docs/metalio4plus.md).
  static S3PanelController instance(
      Supply(), kPins, kE0470a14af,
      {.found = &IsMetalio4Plus, .turn = core::PanelTurn::kClockwise, .taskName = "bn_metalio_panel"});
  return instance;
}

}  // namespace bn::hw
