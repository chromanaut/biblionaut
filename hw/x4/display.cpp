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

// The Xteink X4's panel, on an SSD1677 controller. The driver in
// hw/parts/ssd1677.h drives it, and this file supplies this panel's values
// (docs/panel-and-buttons.md).
//
// The set-up values and the waveform of the gray pass come from the OpenX4
// community SDK (THIRD_PARTY.md), which worked them out for this panel.

namespace bn::hw {

namespace {

// Returns whether this is an X4, and the bus that its panel shares with the
// card is set up.
bool Ready() noexcept {
  // WARNING: Never send these commands to an X3. Its panel has another kind of
  // controller, which interprets them differently. Its select line is the same
  // pin. Hold it high, so that the controller ignores what the firmware sends
  // to the card on the same bus.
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
    // Switches the device off if a bump of Power started it, before the panel
    // changes (esp32/start_press.h).
    .beforeRefresh = []() noexcept { X4StartPress().Confirm(X4Power()); },
    .size = {.width = 800, .height = 480},
    // The panel's rows are turned a quarter-turn counterclockwise from the
    // reading orientation.
    .turn = core::PanelTurn::kClockwise,
    // The panel's maker set the controller to swap the roles of its two
    // memories after every fast refresh ("RAM ping-pong" in its datasheet).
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
