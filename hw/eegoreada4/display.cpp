#include "eegoreada4/display.h"

#include <driver/gpio.h>
#include <driver/spi_master.h>
#include <esp_err.h>
#include <esp_rom_sys.h>
#include <esp_timer.h>

#include <array>
#include <cstdint>

#include "core/display.h"
#include "core/start.h"
#include "eegoreada4/board.h"
#include "eegoreada4/busy.h"
#include "eegoreada4/power.h"
#include "eegoreada4/waveforms.h"
#include "esp32/start_press.h"
#include "hw/busy_watch.h"
#include "hw/plane_controller.h"
#include "hw/platform.h"
#include "hw/trace_ids.h"
#include "parts/uc82xx.h"

// The panel of the Eegoread A4 and A4 Lite: 768 x 552 pixels, black and white,
// with two grays between them after a gray pass, on a UC8279C controller, which
// the driver in hw/parts/uc82xx.h drives over an SPI bus of the panel's own.
// This file states what that driver needs to know about this panel, and does
// what this controller needs done differently from the X3's:
//
//  - A half refresh is the maker's, and a full refresh drives each pixel to the
//    other color and back before it. Both depend on the new image alone.
//  - The controller's memory has 600 rows, of which the glass has the first 552.
//    The rest stay white.
//  - The driver switches the voltages off before it resets the controller
//    (BeforeReset()).
//  - After each refresh FreeInk's driver writes the old image again. This one
//    does not need to, because the controller copies the new image into it.
//
// The values sent while setting up the panel come from FreeInk's driver for the
// A4 (see THIRD_PARTY.md), which took them from the maker's firmware.

namespace bn::hw {

namespace {

constexpr gpio_num_t kPinClock = GPIO_NUM_42;
constexpr gpio_num_t kPinDataOut = GPIO_NUM_45;
constexpr gpio_num_t kPinSelect = GPIO_NUM_21;
constexpr gpio_num_t kPinDataNotCommand = GPIO_NUM_14;
constexpr gpio_num_t kPinReset = GPIO_NUM_13;

// The controller has power and is still listening while the chip sleeps
// lightly, so none of its lines may float.
constexpr std::array kKeptThroughSleep = {kPinClock, kPinDataOut, kPinSelect, kPinDataNotCommand, kPinReset};

constexpr Uc82xxPanel kPanel = {
    .host = SPI3_HOST,
    .select = kPinSelect,
    .dataNotCommand = kPinDataNotCommand,
    .reset = kPinReset,
    .busy = GPIO_NUM_41,
    .clockHz = 20'000'000,
    .keptThroughSleep = kKeptThroughSleep,
    // A bump of Power must not change what the panel shows.
    .beforeRefresh = []() noexcept { EegoreadA4StartPress().Confirm(EegoreadA4PowerPort()); },
    // Both models have rounded corners. This estimate leaves 34 pixels clear
    // on each side of a line eight pixels from the top or bottom.
    .size = {.width = 768, .height = 552, .cornerRadius = 64},
    // FreeInk's notes say that the 2 ms which reset the X3's controller are too
    // short for this one.
    .resetUs = 10'000,
    // FreeInk's pause after a reset.
    .afterResetMs = 100,
};
// The rows of the controller's memory.
constexpr std::uint16_t kMemoryRows = 600;

// The common electrode's voltage, as the maker's firmware sets it. The best
// value differs a little from one panel to another.
constexpr std::uint8_t kVcom = 0x32;

// "VCOM and data interval", as the maker's firmware sends it. Its top two bits
// choose how the controller drives the edge around the picture: not at all, or
// as a pixel that goes from black to white.
constexpr std::array<std::uint8_t, 1> kEdgeAlone = {0xD7};
constexpr std::array<std::uint8_t, 1> kEdgeToWhite = {0x97};

// The tables depend on the new image alone, so the old one need not hold what
// the panel shows.
constexpr Uc82xxBank kFlashBank = {.interval = kEdgeToWhite,
                                   .common = eegoreada4::kFlashCommon,
                                   .whiteToWhite = eegoreada4::kFlashToWhite,
                                   .blackToWhite = eegoreada4::kFlashToWhite,
                                   .whiteToBlack = eegoreada4::kFlashToBlack,
                                   .blackToBlack = eegoreada4::kFlashToBlack};
constexpr Uc82xxBank kCleanBank = {.interval = kEdgeToWhite,
                                   .common = eegoreada4::kCleanCommon,
                                   .whiteToWhite = eegoreada4::kCleanToWhite,
                                   .blackToWhite = eegoreada4::kCleanToWhite,
                                   .whiteToBlack = eegoreada4::kCleanToBlack,
                                   .blackToBlack = eegoreada4::kCleanToBlack};
constexpr Uc82xxBank kFastBank = {.interval = kEdgeAlone,
                                  .common = eegoreada4::kFastCommon,
                                  .whiteToWhite = eegoreada4::kFastHold,
                                  .blackToWhite = eegoreada4::kFastToWhite,
                                  .whiteToBlack = eegoreada4::kFastToBlack,
                                  .blackToBlack = eegoreada4::kFastToBlack};
// In a gray pass the two images hold marks, not pictures: a set bit in the old
// one for every gray, and in the new one too for a dark gray
// (PlaneController::StartGrayRefresh()).
constexpr Uc82xxBank kGrayBank = {.interval = kEdgeAlone,
                                  .common = eegoreada4::kGrayCommon,
                                  .whiteToWhite = eegoreada4::kGrayDark,
                                  .blackToWhite = eegoreada4::kGrayCommon,
                                  .whiteToBlack = eegoreada4::kGrayLight,
                                  .blackToBlack = eegoreada4::kGrayCommon};

// Before a reset, how long the driver waits for the controller to finish what
// it is doing, which is longer than any refresh takes and shorter than the
// watchdog allows; how long it then waits for the voltages to be off, twice
// what that takes on an A4 Lite; and how many times it tells the controller to
// switch them off.
constexpr std::int64_t kMostFinishingUs = 2'500'000;
constexpr std::int64_t kMostStoppingUs = 100'000;
constexpr int kSwitchOffTries = 3;

class EegoreadA4Display final : public Uc82xx {
 public:
  EegoreadA4Display() noexcept : Uc82xx(kPanel) {}

  [[nodiscard]] bool Start() noexcept override {
    // On another board these pins serve other purposes.
    return kEegoreadA4Board.Found() && StartPanel();
  }

  [[nodiscard]] bool StartRefresh(core::RefreshMode mode, AfterRefresh after) noexcept override {
    switch (mode) {
      case core::RefreshMode::kFull:
        return StartOne(kCleanBank, kSpanRefreshFull, after);
      case core::RefreshMode::kHalf:
        return StartOne(kFlashBank, kSpanRefreshHalf, after);
      case core::RefreshMode::kFast:
        return StartOne(kFastBank, kSpanRefreshFast, after);
    }
    return false;
  }

  [[nodiscard]] bool StartGrayRefresh(AfterRefresh after) noexcept override {
    return StartOne(kGrayBank, kSpanRefreshGray, after);
  }

 private:
  [[nodiscard]] bool StartOne(const Uc82xxBank& bank, core::SpanId span, AfterRefresh after) noexcept {
    return StartChain(std::array{Refresh{.bank = &bank, .span = span}}, after);
  }

  [[nodiscard]] bool StartBus() noexcept override {
    if (busUp_) {
      return true;
    }
    spi_bus_config_t bus = {};
    bus.mosi_io_num = kPinDataOut;
    bus.miso_io_num = -1;
    bus.sclk_io_num = kPinClock;
    bus.quadwp_io_num = -1;
    bus.quadhd_io_num = -1;
    bus.max_transfer_sz = static_cast<int>(kBufferBytes);
    busUp_ = spi_bus_initialize(kPanel.host, &bus, SPI_DMA_CH_AUTO) == ESP_OK;
    return busUp_;
  }

  // The maker's set-up, as FreeInk sends it.
  [[nodiscard]] bool SendSetUp() noexcept override {
    return Command(kPanelSetting, std::uint8_t{0x3F}, std::uint8_t{0x4A}) &&
           Command(kPowerOffSequence, std::uint8_t{0x20}) &&
           Command(kPowerSetting, std::uint8_t{0x03}, std::uint8_t{0x00}, std::uint8_t{0x72}, std::uint8_t{0x72}) &&
           Command(kBoosterSoftStart, std::uint8_t{0x25}, std::uint8_t{0x25}, std::uint8_t{0x3C}) &&
           Command(kVcomDc, kVcom) && Command(kPll, std::uint8_t{0x0F}) &&
           Command(kResolution, HighByte(kPanel.size.width), LowByte(kPanel.size.width), HighByte(kMemoryRows),
                   LowByte(kMemoryRows)) &&
           Command(kGateSourceStart, std::uint8_t{0x00}, std::uint8_t{0x00}, std::uint8_t{0x00}, std::uint8_t{0x00}) &&
           Command(kLevelSelection, std::uint8_t{0x02}) && FillWhite(DisplayPlane::kOld, kMemoryRows) &&
           FillWhite(DisplayPlane::kNew, kMemoryRows) && AwaitBusyHigh(kMaxSettleUs);
  }

  // Returns false also if BUSY never fell (eegoreada4/busy.h).
  [[nodiscard]] bool SendAndWatch(std::uint8_t command, const BusySpell& spell) noexcept override {
    if (command == kPowerOn) {
      // From here on they may be on, even if the driver never sees the
      // controller begin.
      SetVoltagesOn(true);
    }
    return Command(command) && eegoreada4::WatchBusy(
                                   Watch(), spell, [](std::uint32_t us) { esp_rom_delay_us(us); },
                                   [this] { return BusyLow(); }, [] { return esp_timer_get_time(); });
  }

  [[nodiscard]] bool SwitchOffForSleep() noexcept override { return SwitchOffAndWait(kMaxPowerUs); }

  // Switches the voltages off, if they may be on, before the controller is
  // reset: nothing has shown what a reset does to them, and FreeInk's driver
  // switches them off before every reset. A controller at work accepts no
  // command, so this waits for it to finish first. One that never finishes is
  // reset as it is, because only a reset can still stop it.
  void BeforeReset() noexcept override {
    if (!resetBefore_) {
      // A run that crashed may have ended in a refresh, and the controller has
      // kept its voltages on since: it does not restart with the processor.
      const core::StartCause cause = WhyStarted();
      SetVoltagesOn(cause == core::StartCause::kCrash || cause == core::StartCause::kWatchdog);
      resetBefore_ = true;
    }
    std::int64_t mostUs = kMostFinishingUs;
    for (int tried = 0; VoltagesOn() && tried < kSwitchOffTries && AwaitBusyHigh(mostUs); ++tried) {
      NoteSpellOver();
      if (VoltagesOn()) {
        (void)SwitchOffAndWait(kMostStoppingUs);
      }
      mostUs = kMostStoppingUs;
    }
  }

  bool SwitchOffAndWait(std::int64_t maxUs) noexcept {
    if (!BeginSpell(kPowerOff, kSpanPanelPowerOff, 0, maxUs)) {
      return false;
    }
    // The controller may already have finished before we armed the watch.
    const bool finished = !BusyLow() || AwaitSignal(maxUs);
    StopExpecting();
    if (!finished || BusyLow()) {
      return false;
    }
    SetVoltagesOn(false);
    return true;
  }

  bool busUp_ = false;
  bool resetBefore_ = false;  // This run has reset the controller, or begun to.
};

}  // namespace

PlaneController& EegoreadA4Panel() noexcept {
  static EegoreadA4Display instance;
  return instance;
}

}  // namespace bn::hw
