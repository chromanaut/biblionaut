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

// The Xteink X3's panel: 792 x 528 pixels, black and white, with two grays
// between them after a gray pass, on a UC8253 controller, which the driver in
// hw/parts/uc82xx.h drives. This file states what that driver needs to know
// about this panel, and does what this controller needs done differently from
// the Eegoread A4's:
//
//  - A full refresh is two refreshes. The full table drives each pixel by
//    both planes, and the old-image plane does not hold what the panel
//    shows if the caller has written it, or after a gray pass, or after
//    Start(). The half table drives each pixel by the new-image plane
//    alone, so it goes first and leaves the panel showing the new image.
//    The copy then leaves both planes holding that image, and the full
//    table runs on correct planes.
//  - It runs at 26.7 MHz, the fastest clock the chip provides below 40
//    MHz, not at 40 MHz as the X4's does.
//  - The driver resets it without switching its voltages off first. On a
//    reset the controller disables every function and releases its source,
//    gate, border and VCOM outputs, as its datasheet states, so a refresh in
//    progress ends.
//
// The values sent while setting up the panel, and the tables, come from the
// OpenX4 community SDK (see THIRD_PARTY.md), which worked them out for this
// panel; testing on the X3 itself established the rest.

namespace bn::hw {

namespace {

constexpr Uc82xxPanel kPanel = {
    .wiring = {.host = kSharedSpiHost,
               .select = kPinPanelSelect,
               .dataNotCommand = GPIO_NUM_4,
               .reset = GPIO_NUM_5,
               .busy = GPIO_NUM_6,
               // 80 MHz divided by 3: the fastest clock the chip provides below
               // 40 MHz. At 40 MHz the controller accepts neither commands nor
               // data.
               .clockHz = 26'666'667,
               .mostTransferBytes = kSpiMaxTransferBytes},
    .size = {.width = 792, .height = 528},
    .resetUs = 2'000,
    // The SDK's pause after a reset.
    .afterResetMs = 70,
};

// "VCOM and data interval": its first byte differs between the banks, and its
// second is the same for all.
//
// 29h: bit 3 set, which turns on the copy of the new image into the old, as
// the maker's own loaders send it with the full table.
constexpr std::array<std::uint8_t, 2> kInterval = {0x29, 0x07};
// A9h, as the maker's firmware sends it with the half table, also with bit
// 3 set.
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
// The gray pass's tables, each assigned to different pixels than the SDK
// assigns it to. Measured on an X3, starting from black, the SDK's (0,1)
// table produces a light gray, its (1,1) table a dark gray, and its (1,0)
// and (0,0) tables leave a pixel black. core/display.h marks a light gray
// as (1,0) and a dark gray as (1,1), and leaves (0,0) unchanged. So the
// light gray's table goes to (1,0), the dark gray's stays at (1,1), and the
// table that drives nothing goes to (0,1), which the pass does not use, and
// to (0,0). The caller then writes the planes in the interface's form, for
// either device. FreeInk does the same with these tables for its own gray
// pass (THIRD_PARTY.md).
constexpr Uc82xxBank kGrayBank = {.interval = kInterval,
                                  .common = x3::kGrayVcom,
                                  .whiteToWhite = x3::kGrayWw,
                                  .blackToWhite = x3::kGrayBb,
                                  .whiteToBlack = x3::kGrayBw,
                                  .blackToBlack = x3::kGrayBb};

// The longest that the driver waits for BUSY to fall after a command that makes
// the controller busy. BUSY falls as the controller begins the command, so this
// limit does not depend on how long a refresh takes. It falls within
// microseconds of the command to switch the voltages off. Only a controller that
// does not act on the command costs the whole wait, so the limit is far longer
// than BUSY needs.
constexpr std::uint32_t kMostBeginUs = 20'000;

class X3Display final : public Uc82xx {
 public:
  X3Display() noexcept : Uc82xx(kPanel) {}

  [[nodiscard]] bool Start() noexcept override {
    // In an X4 these pins reach a controller of another kind, which would
    // interpret this driver's commands differently, so leave it alone. Hold
    // its select line, the same pin, high, so that the controller ignores
    // what the firmware sends to the card over the same wires.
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
        // Two refreshes: see the top of this file.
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

  // The SDK's set-up, as it sends it. The resolution is 792 sources by 600
  // gates, of which the first 528 reach the glass. "Data stop" goes only after
  // whole planes, as in the SDK (see hw/parts/uc82xx.h).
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

  // Returns false also if the controller begins neither the refresh nor the
  // switch-off that it was sent: no end would ever come. When the voltages are
  // already on, this controller answers a command to switch them on with no
  // spell of BUSY at all, so that is no failure. The driver then expects no end,
  // and sends the refresh next, which shows whether the controller answers.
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

  // The controller goes to sleep even if it did not begin to switch the
  // voltages off, or did not report the end.
  [[nodiscard]] bool SwitchOffForSleep() noexcept override {
    if (BeginSpell(kPowerOff, kSpanPanelPowerOff, 0, kMaxPowerUs)) {
      // The interrupt also signals an end that it has already taken.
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
