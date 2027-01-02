#pragma once

#include <driver/gpio.h>

#include <cstdint>

#include "s3panel/panel_bus.h"
#include "s3panel/panel_controller.h"

#ifndef BN_METALIO4PLUS_VCOM_MV
#define BN_METALIO4PLUS_VCOM_MV 1200
#endif

// The Metalio E-Ink 4 Plus's panel, an E0470A14-AF: an S3PanelController
// (s3panel/panel_controller.h) on the board's pins. A TPS65185, whose control
// lines are on the expander (metalio4plus/board.h), supplies the panel's
// voltages. docs/metalio4plus.md (The panel) lists the pins, and gives the
// order of the steps that switch the voltages.
//
// Every refresh switches on high voltages. Flash a firmware that drives this
// panel only while the device's owner is watching.

namespace bn::hw {

// The panel's output enable (XOE), which enables its drivers, and MODE. A crash
// lowers them before it lowers the panel's voltages (metalio4plus/board.cpp).
inline constexpr gpio_num_t kMetalio4PlusOutputEnable = GPIO_NUM_18;
inline constexpr gpio_num_t kMetalio4PlusMode = GPIO_NUM_19;

// The E0470A14-AF, with the size, the clock, and the ten clocks after each row
// that the maker's firmware uses. A frame of 684 rows at 40 us lasts about as
// long as one of 540 rows at 50 us on the T5's panel, an ED047TC1 (27 ms). The
// frames for the grays were measured on a device (docs/metalio4plus.md, The
// grays): one frame that drove each row for only 4 us made the same dark gray
// as one at 20 us. The gap between rows, the rows before the first, and the
// order of a byte's pixels are the ED047TC1's.
inline constexpr S3PanelShape kE0470a14af{.width = 1216,
                                          .rows = 684,
                                          .rowPadding = 10,
                                          .clockHz = 20'000'000,
                                          .timing = {.rowUs = 40, .gapUs = 2, .rowsBeforeFirst = 4},
                                          .frames = {.toBlack = 4, .darkGray = 1, .lightGray = 2, .toWhite = 6},
                                          .order = PixelOrder::kFirstHighest};
static_assert(kE0470a14af.width % 8 == 0);

// VCOM in millivolts below 0, which the build sets
// (app/firmware/CMakeLists.txt). 1200 is the maker's value.
inline constexpr std::uint16_t kMetalio4PlusVcomMv = BN_METALIO4PLUS_VCOM_MV;

// Returns the board's one panel. Its Start() fails on any other board.
S3PanelController& Metalio4PlusPanel() noexcept;

// Measures the panel's VCOM and logs it (docs/metalio4plus.md, Measuring VCOM).
// Waits for a key first: a volume key starts the measurement, and the power key
// skips it. Returns with the rails down and the TPS65185 asleep. Does not use
// the result, and never stores it in the chip.
//
// The measurement switches on the panel's high voltages, so the device's owner
// must watch. Call it at start, before the application starts the panel.
void MeasureMetalio4PlusVcom() noexcept;

}  // namespace bn::hw
