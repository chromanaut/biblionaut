#include "core/display.h"

#include <driver/gpio.h>
#include <esp_rom_sys.h>

#include <array>
#include <cstdint>
#include <utility>

#include "core/trace.h"
#include "hw/busy_watch.h"
#include "hw/plane_controller.h"
#include "hw/trace_ids.h"
#include "parts/uc82xx.h"
#include "x3/waveforms.h"
#include "xteink/board.h"
#include "xteink/panels.h"
#include "xteink/spi_bus.h"

// The Xteink X3's panel, on a UC8253 controller. The driver in
// hw/parts/uc82xx.h drives it, and this file supplies the values and the steps
// that this panel needs (docs/panel-and-buttons.md, The X3's panel).
//
// The driver resets this controller without switching its voltages off first.
// Its datasheet states that on a reset it disables every function and releases
// its source, gate, border, and VCOM outputs, so a refresh in progress ends.
//
// The set-up values and the tables come from the OpenX4 community SDK
// (THIRD_PARTY.md), which worked them out for this panel.

namespace bn::hw {

namespace {

constexpr Uc82xxPanel kPanel = {
    .wiring = {.host = kSharedSpiHost,
               .select = kPinPanelSelect,
               .dataNotCommand = GPIO_NUM_4,
               .reset = GPIO_NUM_5,
               .busy = GPIO_NUM_6,
               // 80 MHz divided by 3, the chip's fastest clock below 40 MHz. At
               // 40 MHz, the controller accepts neither commands nor data.
               .clockHz = 26'666'667,
               .mostTransferBytes = kSpiMaxTransferBytes},
    .size = {.width = 792, .height = 528},
    .resetUs = 2'000,
    // The SDK's pause after a reset.
    .afterResetMs = 70,
};

// "VCOM and data interval". Bit 3 of the first byte turns on the copy of the
// new image into the old one. The maker's firmware sends 29h with the full
// table.
constexpr std::array<std::uint8_t, 2> kInterval = {0x29, 0x07};
// The maker's firmware sends A9h with the half table, also with bit 3 set.
constexpr std::array<std::uint8_t, 2> kHalfInterval = {0xA9, 0x07};

constexpr Uc82xxBank kFullBank = {.interval = kInterval,
                                  .common = x3::kFullVcom,
                                  .whiteToWhite = x3::kFullWw,
                                  .blackToWhite = x3::kFullBw,
                                  .whiteToBlack = x3::kFullWb,
                                  .blackToBlack = x3::kFullBb};
constexpr Uc82xxBank kHalfBank = {.interval = kHalfInterval,
                                  .common = x3::kHalfVcom,
                                  .whiteToWhite = x3::kHalfWw,
                                  .blackToWhite = x3::kHalfBw,
                                  .whiteToBlack = x3::kHalfWb,
                                  .blackToBlack = x3::kHalfBb};
constexpr Uc82xxBank kFastBank = {.interval = kInterval,
                                  .common = x3::kFastVcom,
                                  .whiteToWhite = x3::kFastWw,
                                  .blackToWhite = x3::kFastBw,
                                  .whiteToBlack = x3::kFastWb,
                                  .blackToBlack = x3::kFastBb};
// The gray pass. Each pair is a pixel's bit in the old and in the new image. On
// an X3, starting from black, the SDK's table for (0,1) makes a light gray, its
// table for (1,1) makes a dark gray, and its other two leave the pixel black.
// PlaneController::StartGrayRefresh() marks a light gray as (1,0) and a dark
// gray as (1,1). So this bank assigns the SDK's table for (0,1) to (1,0), and
// the table that drives nothing to (0,1), which the pass does not use, and to
// (0,0). FreeInk assigns these tables in the same way (THIRD_PARTY.md).
constexpr Uc82xxBank kGrayBank = {.interval = kInterval,
                                  .common = x3::kGrayVcom,
                                  .whiteToWhite = x3::kGrayWw,
                                  .blackToWhite = x3::kGrayBb,
                                  .whiteToBlack = x3::kGrayBw,
                                  .blackToBlack = x3::kGrayBb};

// The longest wait for BUSY to fall after a command that makes the controller
// busy. BUSY falls as the controller begins the command, within microseconds
// for the switch-off. The limit is far longer, because only a controller that
// does not act on the command causes the whole wait.
constexpr std::uint32_t kMostBeginUs = 20'000;

class X3Display final : public Uc82xx {
 public:
  X3Display() noexcept : Uc82xx(kPanel) {}

  [[nodiscard]] bool Start() noexcept override {
    // WARNING: Never send these commands to an X4. Its panel has another kind
    // of controller, which interprets them differently. Its select line is the
    // same pin. Hold it high, so that the controller ignores what the firmware
    // sends to the card on the same bus.
    const Board board = FindBoard();
    if (board != Board::kX3) {
      gpio_set_level(kPinPanelSelect, 1);
      gpio_set_direction(kPinPanelSelect, GPIO_MODE_OUTPUT);
      gpio_set_level(kPinPanelSelect, 1);
      BN_TRACE_INSTANT(kInstantWrongDevice, std::uint32_t{std::to_underlying(board)});
      return false;
    }
    return StartPanel();
  }

  [[nodiscard]] bool StartRefresh(core::RefreshMode mode, AfterRefresh after) noexcept override {
    switch (mode) {
      case core::RefreshMode::kFull:
        // The full table depends on both planes, and the old image may not
        // match the panel. The half table depends on the new image alone, and
        // the controller then copies the new image into the old one. So the
        // half table goes first.
        return StartChain(std::array{Refresh{.bank = &kHalfBank, .span = kSpanRefreshFullFirst},
                                     Refresh{.bank = &kFullBank, .span = kSpanRefreshFull}},
                          after);
      case core::RefreshMode::kHalf:
        return StartChain(std::array{Refresh{.bank = &kHalfBank, .span = kSpanRefreshHalf}}, after);
      case core::RefreshMode::kFast:
        return StartChain(std::array{Refresh{.bank = &kFastBank, .span = kSpanRefreshFast}}, after);
    }
    return false;
  }

  [[nodiscard]] bool StartGrayRefresh(AfterRefresh after) noexcept override {
    return StartChain(std::array{Refresh{.bank = &kGrayBank, .span = kSpanRefreshGray}}, after);
  }

 private:
  [[nodiscard]] bool StartBus() noexcept override { return StartSharedSpiBus(); }

  // Sends the SDK's set-up. The resolution is 792 sources by 600 gates, of
  // which the glass shows the first 528. "Data stop" is safe only after a whole
  // plane (hw/parts/uc82xx.h).
  [[nodiscard]] bool SendSetUp() noexcept override {
    return Command(kPanelSetting, std::uint8_t{0x3F}, std::uint8_t{0x0A}) &&
           Command(kResolution, std::uint8_t{0x03}, std::uint8_t{0x18}, std::uint8_t{0x02}, std::uint8_t{0x58}) &&
           Command(kGateSourceStart, std::uint8_t{0x00}, std::uint8_t{0x00}, std::uint8_t{0x00}, std::uint8_t{0x00}) &&
           Command(kPowerOffSequence, std::uint8_t{0x20}) &&
           Command(kPowerSetting, std::uint8_t{0x07}, std::uint8_t{0x17}, std::uint8_t{0x3F}, std::uint8_t{0x3F},
                   std::uint8_t{0x17}) &&
           Command(kVcomDc, std::uint8_t{0x24}) &&
           Command(kBoosterSoftStart, std::uint8_t{0x25}, std::uint8_t{0x25}, std::uint8_t{0x3C}, std::uint8_t{0x37}) &&
           Command(kPll, std::uint8_t{0x09}) && Command(kLevelSelection, std::uint8_t{0x02}) &&
           FillWhite(DisplayPlane::kOld, kPanel.size.height) && Command(kDataStop) &&
           FillWhite(DisplayPlane::kNew, kPanel.size.height) && Command(kDataStop);
  }

  // Also returns false if the controller does not begin a refresh or a
  // switch-off. It returns true if the controller does not begin to switch the
  // voltages on, because BUSY does not change if they are already on. The
  // driver then sends the refresh, which shows whether the controller works.
  [[nodiscard]] bool SendAndWatch(std::uint8_t command, const BusySpell& spell) noexcept override {
    Watch().Expect(spell);
    if (!Command(command)) {
      StopExpecting();
      return false;
    }
    const bool began =
        Watch().AwaitBegin(kMostBeginUs, [this] { return BusyLow(); }, [](std::uint32_t us) { esp_rom_delay_us(us); });
    return began || command == kPowerOn;
  }

  // Always returns true: the controller goes to sleep even if it did not begin
  // or finish the switch-off.
  [[nodiscard]] bool SwitchOffForSleep() noexcept override {
    if (BeginSpell(kPowerOff, kSpanPanelPowerOff, 0, kMaxPowerUs)) {
      // If the switch-off is already over, the interrupt has signaled its end,
      // and this returns immediately.
      (void)AwaitSignal(kMaxPowerUs);
      StopExpecting();
    }
    return true;
  }
};

}  // namespace

PlaneController& X3Panel() noexcept {
  static X3Display instance;
  return instance;
}

}  // namespace bn::hw
