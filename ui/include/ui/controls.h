#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

#include "core/input.h"
#include "ui/actions.h"
#include "ui/part_spots.h"

// A page of controls has sliders and options, which the reader changes directly
// on the page. ControlPage changes the controls' values and moves the mark.
// MenuDrawer::DrawRows() draws the page, and returns the positions of its parts
// (PartSpots), which Finger() needs.
//
// docs/controls.md describes what each action and each touch does.

namespace bn::ui {

struct Control {
  enum class Kind : std::uint8_t {
    kSlider,  // A value along a track.
    kOption,  // One of `most` + 1 choices, which the row names.
  };
  std::uint16_t value = 0;
  std::uint16_t most = 100;
  std::uint16_t step = 1;  // How much a button changes the value.
  Kind kind = Kind::kSlider;
};

class ControlPage {
 public:
  static constexpr std::size_t kMostControls = 8;

  // The input that moves the mark to another control.
  enum class MarkedBy : std::uint8_t {
    kButtons,  // Previous, next, and select. A finger also moves the mark.
    kFinger,   // Only a finger. Every button changes the marked control.
  };

  // The effect of an action or of a finger's event.
  enum class Result : std::uint8_t {
    kNothing,  // Nothing changed.
    kChanged,  // The value of a control changed: the marked one, or the slider that the finger holds.
    kMarked,   // The mark moved to another control.
    kLeft,     // The reader chose to leave the page.
  };

  // `controls` must outlast the page. The page ignores any after the first
  // kMostControls.
  explicit ControlPage(std::span<Control> controls, MarkedBy markedBy = MarkedBy::kButtons) noexcept;

  Result Act(Action action) noexcept;
  // Acts on a finger's event (core::IsFinger()) at the pixel `x`, `y` of the
  // page that `spots` describes. Ignores any other event.
  Result Finger(const core::InputEvent& event, std::int32_t x, std::int32_t y, const PartSpots& spots) noexcept;

  // The controls, the index of the marked one, and the index of the slider that
  // a finger holds.
  std::span<Control> Controls() const noexcept { return controls_; }
  std::size_t Mark() const noexcept { return mark_; }
  std::optional<std::size_t> Held() const noexcept { return held_; }

 private:
  // Sets a control to `value`, limited to its range. Returns whether the value
  // changed.
  bool Set(std::size_t index, std::int32_t value) noexcept;
  // Changes the marked control by `by` steps. An option, or a slider if
  // `around` is set, continues from its other end after it reaches an end. Any
  // other slider stops there. Returns whether the value changed.
  bool Step(std::int32_t by, bool around) noexcept;
  // Moves the mark down by `by` controls, wrapping around the page.
  Result MoveMark(std::size_t by) noexcept;

  std::span<Control> controls_;
  MarkedBy markedBy_;
  std::size_t mark_ = 0;
  std::optional<std::size_t> held_;
};

}  // namespace bn::ui
