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

namespace bn::hw {

// The pins of a panel's lines on one board. The ED047TC1's own names are XCL
// for CKH, XSTL for STH, XLE for LE, and SPV for STV.
struct S3PanelPins {
  std::array<gpio_num_t, 8> data;  // D0 to D7.
  gpio_num_t sourceClock;          // CKH: the bus's write strobe.
  gpio_num_t sourceStart;          // STH: the bus's select.
  gpio_num_t dataOrCommand;        // The bus needs this line, but the panel has none.
  gpio_num_t latch;                // LE.
  gpio_num_t gateClock;            // CKV.
  gpio_num_t gateStart;            // STV.
};

// A panel's size and timing.
struct S3PanelShape {
  std::uint16_t width;  // Pixels in a row, a multiple of eight (core/display.h).
  std::uint16_t rows;
  std::uint16_t rowPadding;  // Bytes that drive nothing, sent after each row's codes.
  std::uint32_t clockHz;     // The source driver's clock.
  FrameTiming timing;
  LevelFrameCounts frames;  // The number of frames that drive a pixel to each level.
  PixelOrder order;         // The position of the first of a byte's four pixels.

  // The size of a row's codes, and that size with the padding.
  constexpr std::size_t RowBytes() const noexcept { return DriveRowBytes(width); }
  constexpr std::size_t SentBytes() const noexcept { return RowBytes() + rowPadding; }
};

// The ED047TC1, which the T5 and the PaperS3 have. The padding, the clock, the
// outputs before the first row, and the order of the pixels are those of M5GFX
// for this panel (THIRD_PARTY.md). First light on a T5 (docs/t5.md, First
// light) confirmed the order, and found the numbers of frames for black and
// white. The numbers of frames for the grays come from measurements on a T5
// (docs/t5.md, The grays). Nobody has measured the grays on a PaperS3.
inline constexpr S3PanelShape kEd047tc1{.width = 960,
                                        .rows = 540,
                                        .rowPadding = 8,
                                        .clockHz = 16'000'000,
                                        .timing = {.rowUs = 50, .gapUs = 2, .rowsBeforeFirst = 4},
                                        .frames = {.toBlack = 4, .darkGray = 1, .lightGray = 2, .toWhite = 8},
                                        .order = PixelOrder::kFirstHighest};
static_assert(kEd047tc1.width % 8 == 0);

// The lines of a panel without a controller (hw/frame_clock.h), driven by the
// LCD unit of an ESP32-S3 or an ESP32-S31 (docs/panel-and-buttons.md, Row
// timing and bus failures). The LCD unit sends each row's codes by DMA, and the
// processor sets the latch, the gate clock, and the gate start itself.
//
// Start() claims the pins, and Stop() releases them. If the panel's drivers may
// still be on, call HoldLow() instead of Stop(), and Stop() once the panel's
// voltages are down. ShiftRow() expects a row with its padding, which the
// caller fills with codes that drive nothing.
//
// A row that never finishes must not block the task while the panel's voltages
// are up, and ESP-IDF's driver would wait for that row without a limit. So
// ShiftRow() refuses a third outstanding row, WaitShifted() waits for a limited
// time, and Stop() keeps a bus that still has a row outstanding.
//
// The chip has one LCD unit, so only one task at a time may use any S3PanelBus.
// While one S3PanelBus keeps its bus, no other can start.
class S3PanelBus final : public PanelLines {
 public:
  // The timing of the lines since Measure().
  struct Times {
    std::uint32_t gateHighs = 0;       // Times that the gate clock went high.
    std::uint32_t longestHighUs = 0;   // The longest time that the gate clock was high.
    std::uint32_t highsOverLimit = 0;  // Rows driven longer than the row's time and the slack.
    // Rows in which the bus's interrupt came in the last 10 us of the row's
    // time, or later while the gate clock was still high.
    std::uint32_t interruptsNearFall = 0;
    std::uint32_t highsOverWithInterrupt = 0;  // Rows that count in the two fields above.
    std::uint32_t longestShiftCallUs = 0;      // The longest call of ShiftRow().
    // The times from ShiftRow() until the bus reported the end of the transfer.
    std::uint32_t shifts = 0;
    std::uint64_t shiftsUs = 0;
    std::uint32_t longestShiftUs = 0;
  };

  // The core that the bus's interrupt runs on: the core that calls Start(), or
  // the other one. On the core that times the rows, the interrupt can hold the
  // gate clock high past a row's time.
  enum class InterruptCore : std::uint8_t { kThis, kOther };

  S3PanelBus(const S3PanelPins& pins, const S3PanelShape& shape) noexcept : pins_(pins), shape_(shape) {}

  // The most late rows since Start() before the bus counts as failed. A bus
  // that was delayed once is late for a row or two, and a bus that has stopped
  // is late for every row. The value is an estimate between the two.
  static constexpr std::uint32_t kMostLateShifts = 8;

  // Claims the pins and sets up the bus at `clockHz`, with its interrupt on
  // `core`. Fails while Reclaim() returns false.
  [[nodiscard]] bool Start(std::uint32_t clockHz, InterruptCore core) noexcept;
  // Releases the pins as inputs without a pull, and frees the bus. If a row is
  // still outstanding after about 2 ms, keeps the bus for Reclaim() to free.
  void Stop() noexcept;
  // Drives every line low until Stop(). The pins then ignore the bus, so no row
  // can reach the panel.
  void HoldLow() noexcept;
  [[nodiscard]] bool HeldLow() const noexcept { return heldLow_; }
  // Frees the bus that any S3PanelBus kept in Stop(), if the bus's rows have
  // finished. Returns true if it freed the bus, or if there was none to free.
  // Returns false if a row has not finished. No S3PanelBus can then start until
  // the rows finish or the processor restarts. An S3PanelBus must outlive a bus
  // that it keeps, because the bus's interrupt may still come.
  [[nodiscard]] static bool Reclaim() noexcept;

  // Return the number of rows since Start() that were late to reach the panel,
  // and the number that the bus did not accept. A row that stays outstanding
  // counts as late once for each millisecond. In both cases, the source driver
  // may have driven a row with the previous row's codes.
  std::uint32_t LateShifts() const noexcept { return lateShifts_; }
  std::uint32_t RefusedShifts() const noexcept { return refusedShifts_; }
  // Returns whether the bus has failed since Start(): it did not accept a row,
  // or more than kMostLateShifts rows were late. WaitShifted() then returns
  // false, which ends the frame.
  bool Failed() const noexcept { return refusedShifts_ > 0 || lateShifts_ > kMostLateShifts; }

  // Restarts the measurement. A row counts as over the limit if the panel
  // drives it for longer than `rowUs` plus `slackUs`.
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
  // Returns the number of accepted rows whose transfer has not ended.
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
  // The time when the last row's transfer began, and when the bus's interrupt
  // reported its end, as the low 32 bits of microseconds.
  std::uint32_t shiftBeganUs_ = 0;
  std::atomic<std::uint32_t> shiftEndedUs_{0};
  std::uint64_t gateRoseUs_ = 0;
  std::uint32_t rowUs_ = UINT32_MAX / 2;
  std::uint32_t slackUs_ = 0;
  Times times_;
  // The core that created the bus, or -1 for the core that called Start().
  int otherCore_ = -1;
};

}  // namespace bn::hw
