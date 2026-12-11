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

// The lines of an ED047TC1 (hw/frame_clock.h), a panel with no controller,
// driven by an ESP32-S3. The T5 and the PaperS3 both have this panel, on
// different pins (t5/panel_bus.h, papers3/panel.h).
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
// Each row sent consists of its codes followed by kRowPadding bytes that
// drive nothing, as M5GFX sends them on both boards. The caller builds each
// row, and leaves those bytes as codes that drive nothing.
//
// Start() claims the pins and Stop() releases them as inputs with no pull:
// the lines are driven only while a refresh needs them
// (s3panel/panel_controller.h). Only one task at a time may use the bus. The
// bus's interrupt reports the end of each row's shifting.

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

class S3PanelBus final : public PanelLines {
 public:
  // The bytes of codes a row occupies: 960 pixels, four to a byte.
  static constexpr std::size_t kRowBytes = 240;
  // The bytes that drive nothing, sent after the codes, and the total bytes
  // sent.
  static constexpr std::size_t kRowPadding = 8;
  static constexpr std::size_t kSentBytes = kRowBytes + kRowPadding;
  static constexpr std::uint16_t kRows = 540;
  // The first of a byte's four pixels is in its two highest bits, as M5GFX
  // has it for this panel and the T5's first light confirmed: the other
  // order turns a line one pixel wide into dots.
  static constexpr PixelOrder kPixelOrder = PixelOrder::kFirstHighest;
  // The source driver's clock, as M5GFX runs it for this panel.
  static constexpr std::uint32_t kClockHz = 16'000'000;
  // Each row is driven for 50 us per frame, and the gate clock is low for
  // 2 us between rows. At the start of a frame, the gate driver skips the
  // four outputs before the panel's first row, as M5GFX starts a frame
  // on this panel (THIRD_PARTY.md).
  static constexpr FrameTiming kTiming{.rowUs = 50, .gapUs = 2, .rowsBeforeFirst = 4};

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

  explicit S3PanelBus(const S3PanelPins& pins) noexcept : pins_(pins) {}

  // Claims the pins and sets up the bus at `clockHz`, with its interrupt on
  // `core`.
  [[nodiscard]] bool Start(std::uint32_t clockHz, InterruptCore core) noexcept;
  void Stop() noexcept;

  // The number of rows that took longer than they should to shift in, which
  // would mean that the bus is not keeping up, or not running.
  std::uint32_t LateShifts() const noexcept { return lateShifts_; }

  // Restarts the measurement: a row's time is `rowUs`, and a gate clock held
  // high longer than `rowUs` plus `slackUs` counts as over the limit.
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
  void LetGo() const noexcept;

  const S3PanelPins pins_;
  esp_lcd_i80_bus_handle_t bus_ = nullptr;
  esp_lcd_panel_io_handle_t io_ = nullptr;
  std::uint32_t sent_ = 0;
  std::atomic<std::uint32_t> shifted_{0};
  std::uint32_t lateShifts_ = 0;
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
