#pragma once

#include <esp_lcd_io_i80.h>
#include <esp_lcd_panel_io.h>

#include <atomic>
#include <cstdint>
#include <span>

#include "hw/drive_codes.h"
#include "hw/frame_clock.h"

// The T5's panel lines (hw/frame_clock.h), on the ESP32-S3.
//
// A row of codes goes out on the LCD unit's eight-line bus in its i80 form,
// by DMA: the data on GPIO 5, 6, 7, 15, 16, 17, 18 and 8 (D0 to D7), the
// source driver's clock (CKH) on GPIO 4 as the bus's write strobe, and its
// start line (STH) on GPIO 41 as the bus's select, which is low for as long
// as a row goes out. The bus wants a data-or-command line as well, which
// the panel has not: it is put on GPIO 46, which on this board goes only to
// the select line of a radio the Lite does not have, and held high, where a
// radio would take no notice. The rest are set by the processor: the latch
// (LE) on GPIO 42, the gate driver's clock (CKV) on 48 and its start (STV)
// on 45. The way of it, the select and the data-or-command line among it,
// is M5GFX's for this panel, which the T5S3-Reader drives this board with
// (THIRD_PARTY.md); the code is our own.
//
// Each row sent is its codes and then kRowPadding bytes that drive nothing,
// as the T5S3-Reader sends them on this board: what makes a row is the
// caller's, which leaves those bytes as nothing.
//
// Start() takes the pins and Stop() lets them go, as inputs with no pull:
// the lines are driven only while the panel's 3.3 V is on (t5/panel_power.h).
// Used by one task at a time; the end of a row's shifting is told by the
// bus's interrupt.

namespace bn::hw {

class T5PanelBus final : public PanelLines {
 public:
  // The bytes of codes a row takes: 960 pixels, four to a byte.
  static constexpr std::size_t kRowBytes = 240;
  // The bytes that drive nothing sent after them, and so the bytes sent.
  static constexpr std::size_t kRowPadding = 8;
  static constexpr std::size_t kSentBytes = kRowBytes + kRowPadding;
  static constexpr std::uint16_t kRows = 540;
  // The first of a byte's four pixels is in its two highest bits, as M5GFX
  // has it for this panel and first light showed: the other order turns a
  // line a pixel wide into dots.
  static constexpr PixelOrder kPixelOrder = PixelOrder::kFirstHighest;
  // The source driver's clock, as the T5S3-Reader runs it on this board.
  static constexpr std::uint32_t kClockHz = 16'000'000;
  // Each row driven 50 us a frame, the gate clock low 2 us between rows,
  // and the gate driver's four outputs before the panel's first row passed
  // at the start of a frame, as M5GFX starts one on this panel
  // (THIRD_PARTY.md).
  static constexpr FrameTiming kTiming{.rowUs = 50, .gapUs = 2, .rowsBeforeFirst = 4};

  // What the lines' timing came to since Measure(), as the clock read it
  // at each: how many times the gate clock was raised, the longest it was
  // held high, and how many times it was held longer than a row's time and
  // the slack; how many times the bus's interrupt, saying a row was in,
  // came in the last 10 us of a row's time or after it while the gate clock
  // was still high, and how many of the rows held too long had it so; the
  // longest ShiftRow() took to return; and the time from it to the bus
  // saying the row was in, all of them and the longest.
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

  // The core the bus's interrupt runs on: the one Start() is called on, or
  // the other. The interrupt comes when a row is in, part way through the
  // row before's time; on the core that times the rows, it can hold the
  // gate clock high past that time.
  enum class InterruptCore : std::uint8_t { kThis, kOther };

  // Takes the pins and sets the bus up at `clockHz`, its interrupt on
  // `core`.
  [[nodiscard]] bool Start(std::uint32_t clockHz, InterruptCore core) noexcept;
  void Stop() noexcept;

  // Rows that waited longer than they should have to be shifted in, which
  // would say the bus is not keeping up, or not running.
  std::uint32_t LateShifts() const noexcept { return lateShifts_; }

  // Starts measuring afresh: a row's time is `rowUs`, and a gate clock
  // held high longer than it and `slackUs` is counted as over.
  void Measure(std::uint32_t rowUs, std::uint32_t slackUs) noexcept;
  const Times& Measured() const noexcept { return times_; }

  void SetStart(bool high) noexcept override;
  void SetGateClock(bool high) noexcept override;
  void Latch() noexcept override;
  void ShiftRow(std::span<const std::uint8_t> codes) noexcept override;
  void WaitShifted() noexcept override;
  std::uint64_t NowUs() noexcept override;
  void WaitUntil(std::uint64_t us) noexcept override;

 private:
  static bool OnShifted(esp_lcd_panel_io_handle_t io, esp_lcd_panel_io_event_data_t* data, void* self) noexcept;
  bool MakeBus(std::uint32_t clockHz) noexcept;
  void FreeBus() noexcept;

  esp_lcd_i80_bus_handle_t bus_ = nullptr;
  esp_lcd_panel_io_handle_t io_ = nullptr;
  std::uint32_t sent_ = 0;
  std::atomic<std::uint32_t> shifted_{0};
  std::uint32_t lateShifts_ = 0;
  // The clock when the last row was begun and when the bus said it was in,
  // the latter written by the bus's interrupt: microseconds, the low 32 bits.
  std::uint32_t shiftBeganUs_ = 0;
  std::atomic<std::uint32_t> shiftEndedUs_{0};
  std::uint64_t gateRoseUs_ = 0;
  std::uint32_t rowUs_ = UINT32_MAX / 2;
  std::uint32_t slackUs_ = 0;
  Times times_;
  // The core the bus was made on, when it is not the caller's.
  int otherCore_ = -1;
};

}  // namespace bn::hw
