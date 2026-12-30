#pragma once

#include <driver/gpio.h>
#include <esp_lcd_io_i80.h>
#include <esp_lcd_panel_io.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <span>

#include "hw/drive_codes.h"
#include "hw/frame_clock.h"
#include "hw/level_frames.h"

// The lines of a panel with no controller (hw/frame_clock.h), driven by the
// LCD unit of an ESP32-S3 or an ESP32-S31. The T5 and the PaperS3 both have
// an ED047TC1, on different pins (t5/panel_bus.h, papers3/panel.h), and the
// Metalio E-Ink 4 Plus an E0470A14-AF (metalio4plus/panel.h). Each board
// gives the bus its pins and its panel's shape.
//
// A row of codes goes out by DMA on the LCD unit's eight-line bus in its i80
// form: the data on eight pins (D0 to D7), the source driver's clock (CKH,
// XCL on the panel) as the bus's write strobe, and its start line (STH,
// XSTL) as the bus's select, which stays low while a row goes out. The bus
// also needs a data-or-command line, which the panel lacks: each board names
// a pin that drives nothing it has, and the bus holds it high. The processor
// sets the other lines directly: the latch (LE), the gate driver's clock
// (CKV) and its start (STV, SPV on the panel). This arrangement follows
// M5GFX for this panel, which the T5S3-Reader uses to drive the T5
// (THIRD_PARTY.md); the code is our own.
//
// Each row sent consists of its codes followed by a few bytes that drive
// nothing (S3PanelShape::rowPadding). The caller builds each row, and leaves
// those bytes as codes that drive nothing.
//
// Start() claims the pins and Stop() releases them as inputs with no pull:
// the lines are driven only while a refresh needs them
// (s3panel/panel_controller.h). Between the two, HoldLow() drives them low
// for a panel whose drivers may still be on. Only one task at a time may use
// the LCD unit, through whichever S3PanelBus. The bus's interrupt reports the
// end of each row's shifting.
//
// ESP-IDF's driver of the bus waits without a limit for a row that it has
// accepted, both when it is given a row while two others are outstanding and
// when the bus is freed. If a row never finishes, either call would block for
// good, with the panel's voltages up. So this class makes neither call while
// the driver would wait. WaitShifted() waits instead, for a limited time and
// with no row driven; ShiftRow() refuses a row that the driver has no room
// for; and Stop() lets the lines go and keeps the bus, which Reclaim() frees
// if its rows do finish. Each of these chips has one LCD unit, which serves
// one bus at a time, so until then no other S3PanelBus can start either.

namespace bn::hw {

// The pins of the panel's lines on one board.
struct S3PanelPins {
  std::array<gpio_num_t, 8> data;  // D0 to D7.
  gpio_num_t sourceClock;          // CKH: the bus's write strobe.
  gpio_num_t sourceStart;          // STH: the bus's select.
  gpio_num_t dataOrCommand;        // The bus's data-or-command line, which reaches nothing.
  gpio_num_t latch;                // LE.
  gpio_num_t gateClock;            // CKV.
  gpio_num_t gateStart;            // STV.
};

// A panel's shape and timing, as the bus and the controller drive it.
struct S3PanelShape {
  std::uint16_t width;       // Pixels in a row, a multiple of four: the source driver's outputs.
  std::uint16_t rows;        // The gate driver's rows.
  std::uint16_t rowPadding;  // Bytes that drive nothing, sent after each row's codes.
  std::uint32_t clockHz;     // The source driver's clock.
  FrameTiming timing;
  LevelFrameCounts frames;  // How many of its frames take a pixel to each level.
  PixelOrder order;         // Where a byte holds the first of its four pixels.

  // The bytes of codes a row occupies, four pixels to a byte, and the bytes
  // sent for it.
  constexpr std::size_t RowBytes() const noexcept { return DriveRowBytes(width); }
  constexpr std::size_t SentBytes() const noexcept { return RowBytes() + rowPadding; }
};

// The ED047TC1, as the T5 and the PaperS3 drive it: 960 pixels by 540 rows,
// with eight bytes that drive nothing after each row, as M5GFX sends them on
// both boards. The first of a byte's four pixels is in its two highest bits,
// as M5GFX has it for this panel and the T5's first light confirmed: the
// other order turns a line one pixel wide into dots. The source driver's
// clock runs at 16 MHz, as M5GFX runs it for this panel. Each row is driven
// for 50 us per frame, and the gate clock is low for 2 us between rows. At
// the start of a frame, the gate driver skips the four outputs before the
// panel's first row, as M5GFX starts a frame on this panel (THIRD_PARTY.md).
// Four frames move a pixel from white to black, and eight from black to
// white, as the T5's first light found. One frame toward white makes a black
// pixel dark gray, and two make it light gray, as measured on the T5
// (docs/t5.md, The grays). Nobody has measured the PaperS3's.
inline constexpr S3PanelShape kEd047tc1{.width = 960,
                                        .rows = 540,
                                        .rowPadding = 8,
                                        .clockHz = 16'000'000,
                                        .timing = {.rowUs = 50, .gapUs = 2, .rowsBeforeFirst = 4},
                                        .frames = {.toBlack = 4, .darkGray = 1, .lightGray = 2, .toWhite = 8},
                                        .order = PixelOrder::kFirstHighest};

class S3PanelBus final : public PanelLines {
 public:
  // The lines' timing since Measure(), as the clock read it at each event.
  // It records how many times the gate clock was raised, the longest time
  // it was held high, and how many times it was held high longer than a
  // row's time plus the slack. It records how many times the bus's
  // interrupt, which reports that a row is in, came in the last 10 us of a
  // row's time or after it while the gate clock was still high, and how
  // many of the rows held too long had such an interrupt. It records the
  // longest time ShiftRow() took to return, and the time from that call to
  // the bus reporting that the row was in, both in total and the longest.
  struct Times {
    std::uint32_t gateHighs = 0;
    std::uint32_t longestHighUs = 0;
    std::uint32_t highsOverLimit = 0;
    std::uint32_t interruptsNearFall = 0;
    std::uint32_t highsOverWithInterrupt = 0;
    std::uint32_t longestShiftCallUs = 0;
    std::uint32_t shifts = 0;
    std::uint64_t shiftsUs = 0;
    std::uint32_t longestShiftUs = 0;
  };

  // The core that the bus's interrupt runs on: the core that calls Start(),
  // or the other one. The interrupt arrives when a row is in, partway
  // through the previous row's time. On the core that times the rows, it
  // can hold the gate clock high past that time.
  enum class InterruptCore : std::uint8_t { kThis, kOther };

  S3PanelBus(const S3PanelPins& pins, const S3PanelShape& shape) noexcept : pins_(pins), shape_(shape) {}

  // The most rows that may shift in late after Start() before the bus counts
  // as failed. A bus that was held up once is late for a row or two; one that
  // has stopped is late for every row. The value lies between the two, and
  // was not measured.
  static constexpr std::uint32_t kMostLateShifts = 8;

  // Claims the pins and sets up the bus at `clockHz`, with its interrupt on
  // `core`. Fails while Reclaim() does.
  [[nodiscard]] bool Start(std::uint32_t clockHz, InterruptCore core) noexcept;
  // Lets the lines go and frees the bus. If a row is still outstanding after
  // about 2 ms, it lets the lines go and keeps the bus.
  void Stop() noexcept;
  // Drives every line low and keeps it there until Stop(), whatever the bus
  // does: the pins no longer follow it, and nothing more can be sent.
  void HoldLow() noexcept;
  [[nodiscard]] bool HeldLow() const noexcept { return heldLow_; }
  // Frees the bus that a Stop() had to keep, whichever S3PanelBus it was, if
  // its rows have finished since. Returns false if they have not: no
  // S3PanelBus can then send anything, until the rows finish or the processor
  // restarts. Returns true at once if there is no such bus. An S3PanelBus must
  // outlive a bus that it keeps, whose interrupt may still come.
  [[nodiscard]] static bool Reclaim() noexcept;

  // The number of rows since Start() that took longer than they should to
  // shift in, which would mean that the bus is not keeping up, or not
  // running, and of rows that the bus did not accept at all. A row that holds
  // the bus up for longer counts once more for each millisecond. In either case
  // the source driver may have driven a row with the codes of the row before
  // it.
  std::uint32_t LateShifts() const noexcept { return lateShifts_; }
  std::uint32_t RefusedShifts() const noexcept { return refusedShifts_; }
  // Whether the bus has failed since Start(): it did not accept a row, or
  // more than kMostLateShifts were late. Nothing more is worth sending then,
  // and WaitShifted() ends the frame.
  bool Failed() const noexcept { return refusedShifts_ > 0 || lateShifts_ > kMostLateShifts; }

  // Restarts the measurement: a row's time is `rowUs`, and a gate clock held
  // high longer than `rowUs` plus `slackUs` counts as over the limit.
  void Measure(std::uint32_t rowUs, std::uint32_t slackUs) noexcept;
  const Times& Measured() const noexcept { return times_; }

  void SetStart(bool high) noexcept override;
  void SetGateClock(bool high) noexcept override;
  void Latch() noexcept override;
  void ShiftRow(std::span<const std::uint8_t> codes) noexcept override;
  [[nodiscard]] bool WaitShifted() noexcept override;
  std::uint64_t NowUs() noexcept override;
  void WaitUntil(std::uint64_t us) noexcept override;

 private:
  static bool OnShifted(esp_lcd_panel_io_handle_t io, esp_lcd_panel_io_event_data_t* data, void* self) noexcept;
  // The rows that the driver has accepted and not yet reported in.
  std::uint32_t Outstanding() const noexcept { return sent_ - shifted_.load(std::memory_order_acquire); }
  bool MakeBus(std::uint32_t clockHz) noexcept;
  void FreeBus() noexcept;
  std::uint64_t EveryPin() const noexcept;
  void LetGo() noexcept;

  const S3PanelPins pins_;
  const S3PanelShape shape_;
  esp_lcd_i80_bus_handle_t bus_ = nullptr;
  esp_lcd_panel_io_handle_t io_ = nullptr;
  std::uint32_t sent_ = 0;
  std::atomic<std::uint32_t> shifted_{0};
  std::uint32_t lateShifts_ = 0;
  std::uint32_t refusedShifts_ = 0;
  bool heldLow_ = false;
  // The clock when the last row began and when the bus reported it in, the
  // latter written by the bus's interrupt: the low 32 bits of microseconds.
  std::uint32_t shiftBeganUs_ = 0;
  std::atomic<std::uint32_t> shiftEndedUs_{0};
  std::uint64_t gateRoseUs_ = 0;
  std::uint32_t rowUs_ = UINT32_MAX / 2;
  std::uint32_t slackUs_ = 0;
  Times times_;
  // The core the bus was created on, when it is not the caller's.
  int otherCore_ = -1;
};

}  // namespace bn::hw
