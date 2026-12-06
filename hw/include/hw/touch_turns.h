#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

#include "core/input.h"

// Page turns from a touch panel: a GT911's report read as Goodix's
// programming guide sets it out, a point placed on the page as it is read,
// which way a touch there turns the page, and a finger followed from where
// it lands until it lifts. The T5's input reads its touch panel with these
// (hw/t5/input.cpp), so that a touch counts as one of its buttons held
// while the finger is down; and the desktop, simulating a T5, takes a click
// on the page, or a touch in its script, as a finger
// (hw/desktop/panel_window_sdl.cpp, hw/desktop/scripted_input.h).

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
// turns no page: in the book viewer, the menu.
bool OnConfirmBand(PagePlace place) noexcept;

// The light a touch `across` the band asks for, in thousandths of its full
// current: none at the left edge, all of it at the right, and on a curve
// between (its square), so that the dim end, where the eye tells more
// apart, takes more of the band.
std::uint16_t LightAcross(std::uint16_t across) noexcept;

// A finger on the page, followed from one report to the next: where it
// lands says what it is for as long as it stays down. Landing on the band
// across the top (OnLightBand()), it sets the light as it slides along it
// and holds no button; on the band across the bottom (OnConfirmBand()), it
// holds Confirm; anywhere else, the button TouchTurn() gives.
//
// Not for use from two tasks at once.
class TouchFinger {
 public:
  // The finger is down at `place`. On the light's band, the light it asks
  // for there (LightAcross()), if that is not what it last asked for: so a
  // finger sets the light where it lands on the band, and again as it
  // slides, at each place that asks for another.
  [[nodiscard]] std::optional<std::uint16_t> Down(PagePlace place) noexcept;

  // The finger has lifted, or is taken to have.
  void Lift() noexcept { kind_ = Kind::kUp; }

  // Whether it is down.
  bool IsDown() const noexcept { return kind_ != Kind::kUp; }

  // The button it holds down: none while it is up, or on the light's band.
  std::optional<core::Button> Held() const noexcept;

 private:
  enum class Kind : std::uint8_t { kUp, kButton, kLight };

  Kind kind_ = Kind::kUp;
  core::Button button_ = core::Button::kDown;
  std::uint16_t light_ = 0;  // What it last asked for, on the light's band.
};

}  // namespace bn::hw
