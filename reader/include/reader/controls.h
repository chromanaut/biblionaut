#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

#include "core/input.h"
#include "reader/actions.h"
#include "reader/part_spots.h"

// A page of controls, each on a row of its own: sliders, and options that are
// chosen in place. A screen shows it as it shows a menu's lists
// (reader/menu.h). The page knows nothing about drawing.
// MenuDrawer::DrawRows() draws it and returns where it drew each part
// (reader/part_spots.h), and the page acts on the actions (reader/actions.h) and
// on a finger's events on what was drawn.
//
//   previous, next            mark the control above or below, wrapping around:
//                             Up and Down on the X4. On a page with one
//                             control, raise or lower it
//   next, previous chapter    raise or lower the marked control by its step:
//                             Right and Left
//   select                    marks the next control, wrapping around; or, for
//                             a device with no other button to change a control
//                             with (Select::kChange), raises the marked one,
//                             and from its most begins again at 0
//   back, menu                leave the page
//
// A slider stops at its ends. An option goes on from its last choice to its
// first, and back.
//
// A tap on minus or plus adjusts the slider by one, regardless of the
// physical buttons' step. A finger on the track sets the slider to
// the value under the finger along its track, as each of the finger's moves
// does, wherever on the page the finger slides; its lift lets the slider go.
// So a tap sets a slider where it lands, and a drag follows the finger. A
// finger that lands on an option's row chooses the option's next choice. One
// that lands on Back in the title bar leaves the page.
//
// The controls belong to the screen, which reads their values after each
// change; a page holds at most kMostControls of them.

namespace bn::reader {

struct Control {
  enum class Kind : std::uint8_t {
    kSlider,  // A value along a track.
    kOption,  // One of `most` + 1 choices, which the row names.
  };
  std::uint16_t value = 0;
  std::uint16_t most = 100;
  std::uint16_t step = 1;  // What a button raises or lowers it by.
  Kind kind = Kind::kSlider;
};

class ControlPage {
 public:
  static constexpr std::size_t kMostControls = 8;

  // What the select action does.
  enum class Select : std::uint8_t {
    kNext,    // Marks the next control.
    kChange,  // Changes the marked one.
  };

  // What an action or a finger's event did.
  enum class Result : std::uint8_t {
    kNothing,  // Nothing changed.
    kChanged,  // A control's value changed: the marked one's.
    kMarked,   // The mark moved to another control.
    kLeft,     // The page asks to be left.
  };

  // `controls` outlast the page; it uses at most kMostControls of them.
  explicit ControlPage(std::span<Control> controls, Select select = Select::kNext) noexcept;

  Result Act(Action action) noexcept;
  // Acts on a finger's event (core::IsFinger()) at `x` across and `y` down,
  // in the page's pixels, on the page that `spots` describes. Any other
  // event does nothing.
  Result Finger(const core::InputEvent& event, std::int32_t x, std::int32_t y, const PartSpots& spots) noexcept;

  // The controls, the marked one, and the slider a finger holds, if one does.
  std::span<Control> Controls() const noexcept { return controls_; }
  std::size_t Mark() const noexcept { return mark_; }
  std::optional<std::size_t> Held() const noexcept { return held_; }

 private:
  // Sets control `index` to `value`, within its ends. True if that changed it.
  bool Set(std::size_t index, std::int32_t value) noexcept;
  // Raises the marked control by `by` steps, or lowers it. Past an end, it goes
  // on from the other if it is an option or `around` is set, and otherwise
  // stops. True if that changed it.
  bool Step(std::int32_t by, bool around) noexcept;
  // Marks the control `by` after the marked one, around the page.
  Result MoveMark(std::size_t by) noexcept;

  std::span<Control> controls_;
  Select select_;
  std::size_t mark_ = 0;
  std::optional<std::size_t> held_;
};

}  // namespace bn::reader
