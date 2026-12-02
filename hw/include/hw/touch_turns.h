#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "core/input.h"

// Page turns from a touch panel: a GT911's report read as Goodix's
// programming guide sets it out, a point placed on the page as it is read,
// and which way a touch there turns the page. The T5's input reads its
// touch panel with these (hw/t5/input.cpp), so that a touch counts as one
// of its two buttons held while the finger is down.

namespace bn::hw {

// The bytes a report takes: the status (register 0x814E) and the first
// point after it (0x814F to 0x8156: track, x, y and size, two bytes each
// but the track, low byte first, and a reserved byte).
inline constexpr std::uint16_t kTouchReportRegister = 0x814E;
inline constexpr std::size_t kTouchReportBytes = 9;

struct TouchReport {
  bool fresh = false;       // Status bit 7: a report to take, which is then cleared.
  std::uint8_t points = 0;  // Status bits 3 to 0: fingers on the panel.
  bool key = false;         // Status bit 4: the panel's own key, below it, touched.
  std::uint16_t x = 0;      // The first point's, when there is one.
  std::uint16_t y = 0;
};

// The report in `bytes` (kTouchReportBytes of them); nothing fresh if there
// are fewer.
TouchReport ParseTouchReport(std::span<const std::uint8_t> bytes) noexcept;

// How a touch panel's axes lie against the page as it is read: the
// largest x and y it reports, whether its x runs down the page and its y
// across (swap), and whether the page's across and down then run the
// other way from them.
struct TouchFrame {
  std::uint16_t xMax = 0;
  std::uint16_t yMax = 0;
  bool swap = false;
  bool flipAcross = false;
  bool flipDown = false;
};

// Where a touch is on the page as read, in thousandths: across from the
// left edge, down from the top. A point past the panel's largest is put
// at its edge.
struct PagePlace {
  std::uint16_t across = 0;
  std::uint16_t down = 0;
};

PagePlace PlaceOnPage(std::uint16_t x, std::uint16_t y, const TouchFrame& frame) noexcept;

// The button a touch at `place` stands for: Up, the page before, on the
// left third of the page; Down, the page after, on the rest.
core::Button TouchTurn(PagePlace place) noexcept;

// Whether a touch that begins at `place` is on the band across the top of
// the page that sets the light (its top 80 thousandths), and turns no page.
bool OnLightBand(PagePlace place) noexcept;

// Whether a touch that begins at `place` is on the band across the bottom
// of the page (its bottom 80 thousandths), which stands for Confirm and
// turns no page: in the book viewer, the next size.
bool OnConfirmBand(PagePlace place) noexcept;

// The light a touch `across` the band asks for, in thousandths of its full
// current: none at the left edge, all of it at the right, and on a curve
// between (its square), so that the dim end, where the eye tells more
// apart, takes more of the band.
std::uint16_t LightAcross(std::uint16_t across) noexcept;

}  // namespace bn::hw
