#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

#include "core/input.h"
#include "reader/actions.h"

// A page of controls: sliders, each a value from 0 to its most, that a
// screen shows on a page of their own, as it shows a menu's lists
// (reader/menu.h). The page knows nothing about drawing.
// MenuDrawer::DrawControls() draws it and returns where it drew each part
// (ControlSpots), and the page acts on the actions (reader/actions.h) and
// on a finger's events on what was drawn.
//
//   previous, next chapter    raise the marked slider by its step: Up and
//                             Right on the X4
//   next, previous chapter    lower it by its step: Down and Left
//   select                    marks the next slider, wrapping around
//   back, menu                leave the page
//
// A finger that lands on a slider's row grabs that slider and sets it to
// the value under the finger along its track, as each of the finger's moves
// does, wherever on the page the finger slides; its lift lets the slider go.
// So a tap sets a slider where it lands, and a drag follows the finger. A
// finger that lands on Back in the title bar leaves the page.
//
// The sliders belong to the screen, which reads their values after each
// change; a page holds at most kMostSliders of them.

namespace bn::reader {

struct Slider {
  std::uint16_t value = 0;
  std::uint16_t most = 100;
  std::uint16_t step = 1;  // What a button raises or lowers it by.
};

// Where MenuDrawer::DrawControls() drew a page of controls, in the page's
// pixels.
struct ControlSpots {
  static constexpr std::size_t kMostSliders = 4;

  // A slider's row runs across the whole page, from `top` to `bottom`, and
  // its track from `from`, where the value is 0, to `to`, where it is the
  // slider's most.
  struct Row {
    std::int32_t top = 0;
    std::int32_t bottom = 0;
    std::int32_t from = 0;
    std::int32_t to = 0;
  };

  // The page's width, and whether Back is at the right of the title bar,
  // which runs from the top of the page to `barBottom`.
  std::int32_t width = 0;
  bool back = false;
  std::int32_t barBottom = 0;
  std::array<Row, kMostSliders> rows{};
  std::size_t count = 0;

  // Whether `x` across and `y` down is on Back: the right half of the title
  // bar, where it has Back.
  bool BackAt(std::int32_t x, std::int32_t y) const noexcept;
  // The slider whose row holds `y`, if one does.
  std::optional<std::size_t> RowAt(std::int32_t y) const noexcept;
  // The value of slider `index`, whose most is `most`, under `x` along its
  // track: the nearest whole value, 0 before the track's start and `most`
  // past its end.
  std::uint16_t ValueAt(std::size_t index, std::int32_t x, std::uint16_t most) const noexcept;
};

class ControlPage {
 public:
  static constexpr std::size_t kMostSliders = ControlSpots::kMostSliders;

  // What an action or a finger's event did.
  enum class Result : std::uint8_t {
    kNothing,  // Nothing changed.
    kChanged,  // A slider's value changed.
    kMarked,   // The mark moved to another slider.
    kLeft,     // The page asks to be left.
  };

  // `sliders` outlast the page; it uses at most kMostSliders of them.
  explicit ControlPage(std::span<Slider> sliders) noexcept;

  Result Act(Action action) noexcept;
  // Acts on a finger's event (core::IsFinger()) at `x` across and `y` down,
  // in the page's pixels, on the page that `spots` describes. Any other
  // event does nothing.
  Result Finger(const core::InputEvent& event, std::int32_t x, std::int32_t y, const ControlSpots& spots) noexcept;

  // The sliders, the marked one, and the one a finger holds, if one does.
  std::span<Slider> Sliders() const noexcept { return sliders_; }
  std::size_t Mark() const noexcept { return mark_; }
  std::optional<std::size_t> Held() const noexcept { return held_; }

 private:
  // Sets slider `index` to `value`, within its most. True if that changed it.
  bool Set(std::size_t index, std::int32_t value) noexcept;

  std::span<Slider> sliders_;
  std::size_t mark_ = 0;
  std::optional<std::size_t> held_;
};

}  // namespace bn::reader
