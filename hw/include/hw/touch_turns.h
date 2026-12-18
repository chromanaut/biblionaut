#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

#include "core/input.h"

// The T5 and PaperS3 parse GT911 reports here. They and the Metalio
// place a finger on the page in reading orientation and queue the events
// TouchTrail returns. The screen decides what each touch does.

namespace bn::hw {

// The bytes that a report occupies: the status (register 0x814E) and the first
// point after it (0x814F to 0x8156: track, x, y and size, each two bytes
// except the track, low byte first, and a reserved byte).
inline constexpr std::uint16_t kTouchReportRegister = 0x814E;
inline constexpr std::size_t kTouchReportBytes = 9;

struct TouchReport {
  bool fresh = false;       // Status bit 7: a report to read, which is then cleared.
  std::uint8_t points = 0;  // Status bits 3 to 0: fingers on the panel.
  bool key = false;         // Status bit 4: the panel's own key, below it, touched.
  std::uint16_t x = 0;      // The first point's, when there is one.
  std::uint16_t y = 0;
};

// Parses the report in `bytes` (kTouchReportBytes of them). Returns a report
// that is not fresh if there are fewer.
TouchReport ParseTouchReport(std::span<const std::uint8_t> bytes) noexcept;

// How a touch panel's axes lie against the page in reading orientation: the
// largest x and y it reports, whether its x runs down the page and its y
// across (swap), and whether the page's across and down directions then run
// opposite to them.
struct TouchFrame {
  std::uint16_t xMax = 0;
  std::uint16_t yMax = 0;
  bool swap = false;
  bool flipAcross = false;
  bool flipDown = false;
};

// Where a touch is on the page in reading orientation, in thousandths:
// across from the left edge, and down from the top. A point beyond the
// panel's largest value is placed at the edge.
struct PagePlace {
  std::uint16_t across = 0;
  std::uint16_t down = 0;
};

PagePlace PlaceOnPage(std::uint16_t x, std::uint16_t y, const TouchFrame& frame) noexcept;

// A finger on a panel that reports where it is, tracked from one report to
// the next, as the events that a port queues for it: a touch where it lands,
// a move each time it has slid at least kLeastMove thousandths of the page
// across or down from where the last event placed it, and a lift where it
// was last seen. A move that the port drops, because its queue is nearly
// full, loses nothing that the next move does not carry: each event holds
// where the finger is, not how far it went.
//
// Not for use from two tasks at once.
class TouchTrail {
 public:
  // How far a finger slides, in thousandths of the page, before it is
  // reported to have moved: enough that a finger held still, whose reports
  // wander by a few points of the panel, sends none.
  static constexpr std::uint16_t kLeastMove = 6;

  // Reports that the finger is down at `place` at `timeUs`. Returns a touch
  // if it was up, a move if it has slid far enough, and nothing otherwise.
  [[nodiscard]] std::optional<core::InputEvent> Down(PagePlace place, std::uint64_t timeUs) noexcept;
  // Reports that the finger has lifted, or should be treated as lifted,
  // at `timeUs`. Returns a lift where it was last seen, if it was down.
  [[nodiscard]] std::optional<core::InputEvent> Lift(std::uint64_t timeUs) noexcept;
  bool IsDown() const noexcept { return down_; }

 private:
  bool down_ = false;
  PagePlace told_;  // Where the last event placed it.
  PagePlace seen_;  // Where the last report placed it.
};

}  // namespace bn::hw
