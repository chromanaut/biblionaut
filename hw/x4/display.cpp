#include "core/display.h"

#include <driver/gpio.h>

#include <cstdint>
#include <utility>

#include "core/trace.h"
#include "esp32/start_press.h"
#include "hw/plane_controller.h"
#include "hw/trace_ids.h"
#include "parts/ssd1677.h"
#include "xteink/board.h"
#include "xteink/panels.h"
#include "xteink/power.h"
#include "xteink/spi_bus.h"

// The Xteink X4's panel: 800 x 480 pixels, black and white, with two grays
// between them after a gray pass, on an SSD1677 controller, which the driver
// in hw/parts/ssd1677.h drives. This file states what that driver needs to
// know about this panel.
//
// The panel's maker has set the controller to swap the roles of its two
// memories after every fast refresh ("RAM ping-pong" in its datasheet).
// Testing found that switching the drive voltages off returns them to their
// original roles after fast refreshes alone, but leaves them in another
// arrangement when a half or full refresh was among them
// (hw/plane_controller.h). The driver passes this behavior on unchanged, and
// core/display.h describes what it means for the code that drives the panel.
//
// The values sent while setting up the panel and the waveform of the gray
// pass follow the OpenX4 community SDK (see THIRD_PARTY.md), which worked
// them out for this panel.

namespace bn::hw {

namespace {

// Whether this is an X4 and the bus that its panel shares with the card is
// set up.
bool Ready() noexcept {
  // In an X3 these pins reach a controller of another kind, which would
  // interpret the driver's commands differently, so leave it alone. Hold
  // its select line, the same pin, high, so that the controller ignores
  // what the firmware sends to the card over the same wires.
  const Board board = FindBoard();
  if (board != Board::kX4) {
    gpio_set_level(kPinPanelSelect, 1);
    gpio_set_direction(kPinPanelSelect, GPIO_MODE_OUTPUT);
    gpio_set_level(kPinPanelSelect, 1);
    BN_TRACE_INSTANT(kInstantWrongDevice, std::uint32_t{std::to_underlying(board)});
    return false;
  }
  return StartSharedSpiBus();
}

constexpr Ssd1677Panel kPanel = {
    .wiring = {.host = kSharedSpiHost,
               .select = kPinPanelSelect,
               .dataNotCommand = GPIO_NUM_4,
               .reset = GPIO_NUM_5,
               .busy = GPIO_NUM_6,
               .clockHz = 40'000'000,
               .mostTransferBytes = kSpiMaxTransferBytes},
    .ready = &Ready,
    // A bump of Power must not change what the panel shows.
    .beforeRefresh = []() noexcept { X4StartPress().Confirm(X4Power()); },
    .size = {.width = 800, .height = 480},
    // The panel's rows run across the device, turned a quarter-turn
    // counterclockwise from the way a book is read on it.
    .turn = core::PanelTurn::kClockwise,
    // The panel's maker has set the controller to swap its memories after a
    // fast refresh, and where switching the voltages off leaves them is not
    // always known (see the top of this file).
    .planesKept = PlaneKeeping::kSwapping,
    .boosterSoftStart = {0xAE, 0xC7, 0xC3, 0xC0, 0x40},
    .displayOptions = {},
    .border = 0x01,
    .halfTemperature = 0x5A,
    // Deep sleep that keeps the planes.
    .deepSleepMode = 0x01,
    // The panel's maker stored its waveforms in the controller.
    .full = nullptr,
    .fast = nullptr,
    .gray = {.table = kSsd1677GrayTable,
             .gateVoltage = 0x17,
             .sourceVoltages = {0x41, 0xA8, 0x32},
             .vcom = 0x30,
             .border = kSsd1677LeaveBorder},
};

}  // namespace

hw::PlaneController& X4Panel() noexcept {
  static Ssd1677 instance(kPanel);
  return instance;
}

}  // namespace bn::hw
