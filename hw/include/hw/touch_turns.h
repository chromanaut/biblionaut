#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

#include "core/input.h"

// Turns a touch controller's reports into the events that a port queues. The T5
// and the PaperS3 parse the GT911's reports here, and every touch driver places
// fingers on the page with PlaceOnPage(). The screen decides what a touch does.

namespace bn::hw {

// The GT911's status register, and the size of a report that begins there: the
// status, and the first point at 0x814F to 0x8156. A point is a track number
// (one byte), x, y, and a size (two bytes each, low byte first), and a reserved
// byte.
inline constexpr std::uint16_t kTouchReportRegister = 0x814E;
inline constexpr std::size_t kTouchReportBytes = 9;

struct TouchReport {
  bool fresh = false;       // Status bit 7: the report is new. The firmware clears it after reading.
  std::uint8_t points = 0;  // Status bits 3 to 0: the fingers on the panel.
  bool key = false;         // Status bit 4: a finger is on the key below the page.
  std::uint16_t x = 0;      // The first point, if there is one.
  std::uint16_t y = 0;
};

// Parses kTouchReportBytes bytes. Returns a report that is not fresh if `bytes`
// is shorter.
TouchReport ParseTouchReport(std::span<const std::uint8_t> bytes) noexcept;

// Maps a touch panel's axes to the page in reading orientation. `xMax` and
// `yMax` are the largest values that the panel reports. `swap` is set if the
// panel's x runs down the page. The flips then reverse the page's directions.
struct TouchFrame {
  std::uint16_t xMax = 0;
  std::uint16_t yMax = 0;
  bool swap = false;
  bool flipAcross = false;
  bool flipDown = false;
};

// A place on the page in reading orientation, in thousandths: across from the
// left edge, and down from the top.
struct PagePlace {
  std::uint16_t across = 0;
  std::uint16_t down = 0;
};

// Converts a report's point to a place on the page. A point past the panel's
// largest value becomes a place at the edge.
PagePlace PlaceOnPage(std::uint16_t x, std::uint16_t y, const TouchFrame& frame) noexcept;

// Follows a finger from report to report, and returns the events that a port
// queues: a touch when the finger lands, moves as it slides, and a lift at the
// place in its last report. Each event holds where the finger is, not how far
// it went, so a port with a nearly full queue may drop a move. One task uses it
// at a time.
class TouchTrail {
 public:
  // The distance that a finger must slide before the next move event, in
  // thousandths of the page. The reports of a still finger vary by less.
  static constexpr std::uint16_t kLeastMove = 6;

  // Records the finger at `place`. Returns a touch if the finger was up, a move
  // if it has slid at least kLeastMove across or down since the last event, and
  // nothing otherwise.
  [[nodiscard]] std::optional<core::InputEvent> Down(PagePlace place, std::uint64_t timeUs) noexcept;
  // Records that the finger has lifted. Returns a lift if the finger was down.
  [[nodiscard]] std::optional<core::InputEvent> Lift(std::uint64_t timeUs) noexcept;
  bool IsDown() const noexcept { return down_; }

 private:
  bool down_ = false;
  PagePlace told_;  // The place in the last event.
  PagePlace seen_;  // The place in the last report.
};

}  // namespace bn::hw
