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
#include "esp32/loop.h"
#include "esp32/say_line.h"
#include "hw/drive_codes.h"
#include "hw/frame_clock.h"
#include "metalio4plus/board.h"
#include "metalio4plus/panel_lines.h"
#include "metalio4plus/vcom_readings.h"
#include "parts/tps65185.h"
#include "s3panel/drive_panel.h"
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
constexpr gpio_num_t kPinOutputEnable = kMetalio4PlusOutputEnable;
constexpr gpio_num_t kPinMode = kMetalio4PlusMode;
constexpr gpio_num_t kPinBorder = GPIO_NUM_37;

// XOE falls at least 12 us before the rails go down (panel.h).
constexpr std::uint32_t kDriversOffUs = 20;

// The measurement of VCOM (MeasureMetalio4PlusVcom()). On the T5, whose
// VCOM line has 4.7 uF on it, the floating line took about 22 s to settle.
// What this board has on its line is not known, so the line floats for
// longer, and the readings show whether that was long enough. As on the T5,
// a result counts only if the last three readings are within 10 mV of each
// other and between 0.5 and 3 V.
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

// The TPS65185 as a refresh uses it (panel.h), and as the measurement of
// VCOM does.
//
// The refresh task calls it, so it logs with SayLine(), which any task may
// call while the loop sends the diagnostic stream.
class Metalio4PlusPanelSupply final : public PanelSupply, private Tps65185::Port {
 public:
  [[nodiscard]] bool Up() noexcept override {
    Tps65185::Report report;
    return Prepare() && Say(chip_.Up(report), report);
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

  [[nodiscard]] bool Down() noexcept override {
    HoldControlsLow();
    Tps65185::Report report;
    const bool down = chip_.Down(report);
    SayChip();
    return down;
  }

  // VCOM measured by the chip (parts/tps65185.h).
  [[nodiscard]] bool UpToMeasureVcom() noexcept {
    Tps65185::Report report;
    return Prepare() && Say(chip_.UpToMeasureVcom(report), report);
  }
  [[nodiscard]] bool StartVcomMeasurement() noexcept { return chip_.StartVcomMeasurement(); }
  [[nodiscard]] bool VcomMeasured(bool& done, std::uint16_t& mv) noexcept { return chip_.VcomMeasured(done, mv); }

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
    // They stay low while the chip sleeps lightly between refreshes too.
    for (const gpio_num_t pin : {kPinOutputEnable, kPinMode, kPinBorder}) {
      KeepPinThroughSleep(pin);
    }
  }

  // Everything that comes before the chip's first line rises.
  bool Prepare() noexcept {
    ReleaseHolds();
    HoldControlsLow();
    if (device_ != nullptr) {
      return true;
    }
    i2c_master_bus_handle_t bus = kMetalio4PlusBoard.Bus();
    if (bus == nullptr || !AddI2cPart(bus, Tps65185::kAddress, device_)) {
      device_ = nullptr;
      (void)SayLine("Metalio 4 Plus: panel power failed: adding the TPS65185 to the bus");
      return false;
    }
    return true;
  }

  // Logs the step that failed, if one did, with the chip's fault flags. The
  // voltages are down again by then. Returns `up`.
  bool Say(bool up, const Tps65185::Report& report) noexcept {
    if (up) {
      revision_ = report.revision;
      return true;
    }
    if (report.answered) {
      (void)SayLine("Metalio 4 Plus: panel power: the chip at 0x68 gives revision %02X", report.revision);
    }
    (void)SayLine("Metalio 4 Plus: panel power failed: %s (INT1 %02X, INT2 %02X)", report.failed, report.faults1,
                  report.faults2);
    return false;
  }

  // Logs the chip's revision and the VCOM it was given, once, after the
  // first power-down, so that no log line lengthens the time the voltages
  // are up.
  void SayChip() noexcept {
    if (said_ || revision_ == 0) {
      return;
    }
    said_ = SayLine("Metalio 4 Plus: panel power: TPS65185 revision %02X, VCOM %u mV below 0", revision_,
                    unsigned{chip_.Vcom()});
  }

  // The TPS65185's port: its lines are on the expander (board.h), and XOE
  // and MODE are not.
  bool SetLines(unsigned lines) noexcept override {
    return SetMetalio4PlusPanelLines(((lines & Tps65185::kWakeUp) != 0 ? kTpsWakeUp : 0U) |
                                     ((lines & Tps65185::kPowerUp) != 0 ? kTpsPowerUp : 0U) |
                                     ((lines & Tps65185::kVcomControl) != 0 ? kTpsVcomControl : 0U));
  }
  bool Read(std::uint8_t reg, std::uint8_t& value) noexcept override {
    return device_ != nullptr && i2c_master_transmit_receive(device_, &reg, 1, &value, 1, kBoardI2cTimeoutMs) == ESP_OK;
  }
  bool Write(std::uint8_t reg, std::uint8_t value) noexcept override {
    const std::array<std::uint8_t, 2> bytes = {reg, value};
    return device_ != nullptr && i2c_master_transmit(device_, bytes.data(), bytes.size(), kBoardI2cTimeoutMs) == ESP_OK;
  }
  std::uint64_t NowUs() noexcept override { return Now(); }
  void WaitUs(std::uint32_t us) noexcept override { esp_rom_delay_us(us); }

  Tps65185 chip_{*this, kMetalio4PlusVcomMv, {.readVcomBack = false, .readTemperature = false}};
  i2c_master_dev_handle_t device_ = nullptr;
  std::uint8_t revision_ = 0;  // As the chip gave it when it last came up.
  bool said_ = false;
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
  std::array<unsigned, kVcomReadingCount> mv{};
  std::size_t count = 0;
};

// Sends frames that drive nothing for kVcomFloatUs, with the rails up and
// VCOM floating, and takes a reading each second. Fails if the bus fails, or
// if the chip misses a reading or stops answering. `idle` is a row of codes
// that drive nothing, which serves for every row, because NoDriveRows changes
// none.
bool FloatAndRead(Metalio4PlusPanelSupply& supply, S3PanelBus& bus, std::span<std::uint8_t> idle,
                  VcomReadings& readings) noexcept {
  NoDriveRows rows;
  bool measuring = false;
  const std::uint64_t began = Now();
  for (;;) {
    (void)ClockFrame(bus, rows, kE0470a14af.rows, idle, idle, idle, kE0470a14af.timing);
    if (bus.Failed()) {
      return false;
    }
    // Lets the idle task run, so that the watchdog does not fire.
    vTaskDelay(1);
    const std::uint64_t floated = Now() - began;
    switch (NextVcomStep(floated, readings.count, measuring)) {
      case VcomStep::kComplete:
        return true;
      case VcomStep::kMissed:
        return false;
      case VcomStep::kWait:
        break;
      case VcomStep::kStart:
        if (!supply.StartVcomMeasurement()) {
          return false;
        }
        measuring = true;
        break;
      case VcomStep::kPoll: {
        bool done = false;
        std::uint16_t mv = 0;
        if (!supply.VcomMeasured(done, mv)) {
          return false;
        }
        if (done) {
          esp_rom_printf("Metalio 4 Plus: VCOM after %u ms floating: -%u mV\n", static_cast<unsigned>(floated / 1000),
                         unsigned{mv});
          readings.mv[readings.count] = mv;
          ++readings.count;
          measuring = false;
        }
        break;
      }
    }
  }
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
  if (!kMetalio4PlusBoard.Found()) {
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
  // Static, as the bus below is: a bus that has stopped may still read the row.
  static std::uint8_t* row = nullptr;
  if (row == nullptr) {
    row = static_cast<std::uint8_t*>(heap_caps_malloc(kE0470a14af.SentBytes(), MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL));
  }
  if (row == nullptr) {
    esp_rom_printf("Metalio 4 Plus: VCOM not measured: no memory for a row\n");
    return;
  }
  const std::span<std::uint8_t> idle(row, kE0470a14af.SentBytes());
  std::fill(idle.begin(), idle.end(), DriveByte(Drive::kNone));
  Metalio4PlusPanelSupply& supply = Supply();
  // Static, because it may have to keep a bus that has stopped, whose
  // interrupt may still come (S3PanelBus::Reclaim()).
  static S3PanelBus bus(kPins, kE0470a14af);
  VcomReadings readings;
  const PanelDrive drive = DrivePanel(
      supply, bus, kE0470a14af.clockHz, S3PanelBus::InterruptCore::kOther,
      [&supply] { return supply.UpToMeasureVcom(); },
      [&supply, &idle, &readings] { return FloatAndRead(supply, bus, idle, readings); });
  TakePanelDown(supply, [] {
    esp_rom_printf("Metalio 4 Plus: the panel's voltages may still be UP: cut the power if this line repeats\n");
  });
  if (S3PanelBus::Reclaim()) {
    heap_caps_free(row);
    row = nullptr;
  }
  if (drive != PanelDrive::kSent || readings.count < kVcomSettledReadings) {
    esp_rom_printf("Metalio 4 Plus: VCOM measurement FAILED after %u readings\n",
                   static_cast<unsigned>(readings.count));
    return;
  }
  std::array<unsigned, kVcomSettledReadings> last{};
  std::copy_n(readings.mv.begin() + static_cast<std::ptrdiff_t>(readings.count - last.size()), last.size(),
              last.begin());
  std::sort(last.begin(), last.end());
  const unsigned middle = last[last.size() / 2];
  if (last.back() - last.front() > kVcomSettledMv || last.front() < kVcomLeastMv || last.back() > kVcomMostMv) {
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
  static S3PanelController instance(Supply(), kPins, kE0470a14af,
                                    {.found = []() noexcept { return kMetalio4PlusBoard.Found(); },
                                     .turn = core::PanelTurn::kClockwise,
                                     .taskName = "bn_metalio_panel"});
  return instance;
}

}  // namespace bn::hw
