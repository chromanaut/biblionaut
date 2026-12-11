#pragma once

#include "s3panel/panel_controller.h"

// The PaperS3's panel: an S3PanelController (s3panel/panel_controller.h) on
// the PaperS3's pins, powered through two pins (papers3/board.h).
//
// The data are on GPIO 6, 14, 7, 12, 9, 11, 8 and 10 (D0 to D7), the source
// driver's clock (CKH, XCL on the panel) on GPIO 16 and its start line
// (STH, XSTL) on GPIO 13. The latch (LE, XLE) is on GPIO 15, the gate
// driver's clock (CKV) on 18 and its start (STV, SPV) on 17, as M5Stack's
// schematic and M5GFX have them. The bus's data-or-command line is on
// GPIO43, UART0's transmit line, which on this board goes only to a test
// point: the bus holds it high, as UART0 would when idle. M5GFX puts that
// line on GPIO46 instead, which switches on the high voltages.
//
// GPIO45 powers the panel's logic and also drives its output enable (XOE)
// and MODE1, so the panel's drivers are enabled whenever its logic is
// powered. GPIO46 switches on the boost converter and charge pumps that
// make every high voltage, VCOM among them; the board reports nothing about
// them. So the supply raises GPIO45 before the bus drives the lines, and
// GPIO46 once they are driven: while the high voltages are off, the lines
// that float for that moment cannot move a pixel. After the frames it
// lowers GPIO46 and then GPIO45, while the lines are still driven, as
// M5GFX does on this board (THIRD_PARTY.md), so that no floating line
// reaches drivers that are enabled. The code is our own.

namespace bn::hw {

// The one PaperS3 panel. It works only on a PaperS3: Start() fails on any
// other board.
S3PanelController& PaperS3Panel() noexcept;

}  // namespace bn::hw
