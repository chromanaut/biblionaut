#pragma once

#include <driver/gpio.h>

#include <cstdint>

#include "s3panel/panel_bus.h"
#include "s3panel/panel_controller.h"

#ifndef BN_METALIO4PLUS_VCOM_MV
#define BN_METALIO4PLUS_VCOM_MV 1200
#endif

// The Metalio E-Ink 4 Plus's panel: an S3PanelController
// (s3panel/panel_controller.h) on the board's pins, powered by a TPS65185
// whose lines are on the expander (metalio4plus/board.h).
//
// The panel is an E0470A14-AF, 1216 pixels by 684 rows, with an eight-line
// source bus. Its pins are those of the maker's firmware for the board's
// hardware version 1.4 (CloudZao/Metalio-E-INK4-Plus,
// main/boards/metalio-e-ink4-plus/config.h): the data on GPIO 8 to 15 (D0 to
// D7), the source driver's clock (CKH, XCL on the panel) on GPIO16 and its
// start line (STH, XSTL) on GPIO4; the latch (LE, XLE) on GPIO17; the gate
// driver's clock (CKV) on GPIO40 and its start (STV, SPV) on GPIO35. The
// panel's output enable (XOE) is on GPIO18, MODE on GPIO19, and its border
// on GPIO37, which the firmware holds low as the maker's does.
//
// The bus's data-or-command line is on GPIO39, the processor's UART line to
// the board's Bluetooth chip, which only the processor drives: the bus holds
// it high, as the UART would when idle, and the firmware does not use that
// UART. Every other pin of the chip is either the flash's (GPIO 26 to 32),
// USB's (33 and 34) or wired to a part on this board.
//
// The panel's power follows the TPS65185's datasheet (parts/tps65185.h) and
// the maker's sequence for this board (THIRD_PARTY.md): WAKEUP, the
// TPS65185's revision, VCOM, PWRUP, every rail's enable, the rails good in
// its power-good register, then VCOM_CTRL. XOE and MODE rise once the bus
// drives the
// panel's lines, and fall before the rails go down: XOE at least 12 us
// before them, as the maker's code cites the panel's datasheet (section
// 6.1). Then PWRUP falls, the firmware waits for the rails to go down, and
// WAKEUP falls, which puts the TPS65185 to sleep. The code is our own.

namespace bn::hw {

// The panel's output enable (XOE), which enables its drivers, and MODE. A
// crash lowers them before it takes the panel's power down
// (metalio4plus/board.cpp).
inline constexpr gpio_num_t kMetalio4PlusOutputEnable = GPIO_NUM_18;
inline constexpr gpio_num_t kMetalio4PlusMode = GPIO_NUM_19;

// The E0470A14-AF, as the maker's firmware drives it on this board: 1216
// pixels by 684 rows, at 20 MHz, with ten clocks that drive nothing after
// each row's data (the panel's datasheet, section 6.3.1, as the maker's code
// cites it). Each row is driven for 40 us, so that a frame of 684 rows lasts
// about as long as a frame of the ED047TC1's 540 rows at 50 us (27 ms). One
// frame toward white makes a black pixel dark gray, and two make it light
// gray, as measured on the E-Ink 4 Plus (docs/metalio4plus.md, The grays).
// The gap between rows, the rows before the first, and the order of a byte's
// pixels are the ED047TC1's.
inline constexpr S3PanelShape kE0470a14af{.width = 1216,
                                          .rows = 684,
                                          .rowPadding = 10,
                                          .clockHz = 20'000'000,
                                          .timing = {.rowUs = 40, .gapUs = 2, .rowsBeforeFirst = 4},
                                          .frames = {.toBlack = 4, .darkGray = 1, .lightGray = 2, .toWhite = 6},
                                          .order = PixelOrder::kFirstHighest};

// VCOM in millivolts below 0, as the build sets it
// (app/firmware/CMakeLists.txt): 1200 by default, as the maker's firmware
// sets it on this board (EPD_VCOM_MV).
inline constexpr std::uint16_t kMetalio4PlusVcomMv = BN_METALIO4PLUS_VCOM_MV;

// The one E-Ink 4 Plus panel. It works only on an E-Ink 4 Plus: Start()
// fails on any other board.
S3PanelController& Metalio4PlusPanel() noexcept;

// Measures the panel's own VCOM, as the T5's first light does (docs/t5.md),
// once a volume key is pressed; a press of the power key skips it. It brings
// the rails up with VCOM floating, not driven, scans the panel with frames
// that drive no pixel for kVcomFloatUs, and has the TPS65185 measure the
// floating line at a tenth of a second and every second after that. It logs
// each reading, and at the end whether the last ones agree. It uses the
// result for nothing and stores it nowhere: BN_METALIO4PLUS_VCOM_MV sets
// VCOM for a build. It returns with the rails down and the chip asleep. The
// firmware calls it at start, before the application, only when built with
// -DBN_METALIO4PLUS_MEASURE_VCOM=ON; it switches on the panel's high
// voltages, so its owner watches.
void MeasureMetalio4PlusVcom() noexcept;

}  // namespace bn::hw
