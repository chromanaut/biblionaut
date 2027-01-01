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
#include "esp32/loop.h"
#include "esp32/start_press.h"
#include "hw/busy_watch.h"
#include "hw/plane_controller.h"
#include "hw/platform.h"
#include "hw/trace_ids.h"
#include "parts/uc82xx.h"

// The panel of the Eegoread A4 and A4 Lite, on a UC8279C controller. The driver
// in hw/parts/uc82xx.h drives it, and this file supplies the values and the
// steps that this panel needs (docs/eegoreada4.md, The panel).
//
// The set-up values come from FreeInk's driver for the A4 (THIRD_PARTY.md),
// which took them from the maker's firmware. FreeInk's driver writes the old
// image again after each refresh. This driver does not, because the controller
// copies the new image into the old one.

namespace bn::hw {

namespace {

constexpr gpio_num_t kPinClock = GPIO_NUM_42;
constexpr gpio_num_t kPinDataOut = GPIO_NUM_45;

constexpr Uc82xxPanel kPanel = {
    .wiring = {.host = SPI3_HOST,
               .select = GPIO_NUM_21,
               .dataNotCommand = GPIO_NUM_14,
               .reset = GPIO_NUM_13,
               .busy = GPIO_NUM_41,
               .clockHz = 20'000'000,
               .mostTransferBytes = Uc82xx::kBufferBytes},
    // Switches the device off if a bump of Power started it, before the panel
    // changes (esp32/start_press.h).
    .beforeRefresh = []() noexcept { EegoreadA4StartPress().Confirm(EegoreadA4PowerPort()); },
    // The corner radius is an estimate for both models. It leaves 34 pixels
    // clear on each side of a line eight pixels from the top or bottom.
    .size = {.width = 768, .height = 552, .cornerRadius = 64},
    // FreeInk's notes say that the X3's 2 ms are too short for this controller.
    .resetUs = 10'000,
    // FreeInk's pause after a reset.
    .afterResetMs = 100,
};
// The rows of the controller's memory. The glass shows the first 552.
constexpr std::uint16_t kMemoryRows = 600;

// The common electrode's voltage, as the maker's firmware sets it. The best
// value differs a little from one panel to another.
constexpr std::uint8_t kVcom = 0x32;

// "VCOM and data interval", as the maker's firmware sends it. Its top two bits
// select how the controller drives the edge around the picture: not at all
// (kEdgeAlone), or as a pixel that goes from black to white (kEdgeToWhite).
constexpr std::array<std::uint8_t, 1> kEdgeAlone = {0xD7};
constexpr std::array<std::uint8_t, 1> kEdgeToWhite = {0x97};

// The half refresh. Like the full refresh, it depends on the new image alone,
// so the old image does not have to match the panel.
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
// In a gray pass, the two images hold marks. The old image has a set bit for
// every gray pixel, and the new image for every dark gray one
// (PlaneController::StartGrayRefresh()). The names of the tables therefore
// describe only these bits, not colors.
constexpr Uc82xxBank kGrayBank = {.interval = kEdgeAlone,
                                  .common = eegoreada4::kGrayCommon,
                                  .whiteToWhite = eegoreada4::kGrayDark,
                                  .blackToWhite = eegoreada4::kGrayCommon,
                                  .whiteToBlack = eegoreada4::kGrayLight,
                                  .blackToBlack = eegoreada4::kGrayCommon};

// The limits of BeforeReset(). The wait for the controller to finish is longer
// than any refresh and shorter than the watchdog's limit.
constexpr std::int64_t kMostFinishingUs = 2'500'000;
// The wait for the voltages to be off: twice what an A4 Lite needs.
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
    bus.max_transfer_sz = static_cast<int>(kPanel.wiring.mostTransferBytes);
    busUp_ = spi_bus_initialize(kPanel.wiring.host, &bus, SPI_DMA_CH_AUTO) == ESP_OK;
    // The controller still has power and reads its lines while the chip sleeps
    // lightly, so none of them may float. SpiPanelLink keeps the others.
    KeepPinThroughSleep(kPinClock);
    KeepPinThroughSleep(kPinDataOut);
    return busUp_;
  }

  // Sends the maker's set-up, as FreeInk's driver does.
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

  // Also returns false if the controller did not begin (eegoreada4/busy.h).
  [[nodiscard]] bool SendAndWatch(std::uint8_t command, const BusySpell& spell) noexcept override {
    if (command == kPowerOn) {
      // The voltages may be on from here, even if BUSY never falls.
      SetVoltagesOn(true);
    }
    return Command(command) && eegoreada4::WatchBusy(
                                   Watch(), spell, [](std::uint32_t us) { esp_rom_delay_us(us); },
                                   [this] { return BusyLow(); }, [] { return esp_timer_get_time(); });
  }

  [[nodiscard]] bool SwitchOffForSleep() noexcept override { return SwitchOffAndWait(kMaxPowerUs); }

  // Switches the voltages off if they may be on, because the effect of a reset
  // on them is unknown (docs/eegoreada4.md, Stopping the controller). A busy
  // controller accepts no command, so this function first waits for it to
  // finish. If the controller never finishes, the function returns with the
  // voltages on, because only a reset can still stop the controller.
  void BeforeReset() noexcept override {
    if (!resetBefore_) {
      // The last run may have crashed in the middle of a refresh. The
      // controller does not restart with the processor, so its voltages may
      // still be on.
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
    // The controller may have finished before BeginSpell() armed the watch.
    const bool finished = !BusyLow() || AwaitSignal(maxUs);
    StopExpecting();
    if (!finished || BusyLow()) {
      return false;
    }
    SetVoltagesOn(false);
    return true;
  }

  bool busUp_ = false;
  bool resetBefore_ = false;  // Whether BeforeReset() has run in this run of the firmware.
};

}  // namespace

PlaneController& EegoreadA4Panel() noexcept {
  static EegoreadA4Display instance;
  return instance;
}

}  // namespace bn::hw
