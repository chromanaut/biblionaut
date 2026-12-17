#include "reader/controls.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace bn::reader {

ControlPage::ControlPage(std::span<Slider> sliders) noexcept
    : sliders_(sliders.first(std::min(sliders.size(), kMostSliders))) {}

bool ControlPage::Set(std::size_t index, std::int32_t value) noexcept {
  Slider& slider = sliders_[index];
  const auto clamped = static_cast<std::uint16_t>(std::clamp<std::int32_t>(value, 0, slider.most));
  if (clamped == slider.value) {
    return false;
  }
  slider.value = clamped;
  return true;
}

ControlPage::Result ControlPage::Act(Action action) noexcept {
  if (sliders_.empty()) {
    return action == Action::kBack || action == Action::kMenu ? Result::kLeft : Result::kNothing;
  }
  const Slider& marked = sliders_[mark_];
  switch (action) {
    case Action::kNone:
      return Result::kNothing;
    case Action::kPrevious:
    case Action::kNextChapter:
      return Set(mark_, std::int32_t{marked.value} + marked.step) ? Result::kChanged : Result::kNothing;
    case Action::kNext:
    case Action::kPreviousChapter:
      return Set(mark_, std::int32_t{marked.value} - marked.step) ? Result::kChanged : Result::kNothing;
    case Action::kSelect:
      if (sliders_.size() < 2) {
        return Result::kNothing;
      }
      mark_ = (mark_ + 1) % sliders_.size();
      return Result::kMarked;
    case Action::kBack:
    case Action::kMenu:
      return Result::kLeft;
  }
  return Result::kNothing;
}

ControlPage::Result ControlPage::Finger(const core::InputEvent& event, std::int32_t x, std::int32_t y,
                                        const RowSpots& spots) noexcept {
  switch (event.kind) {
    case core::InputEventKind::kTouch: {
      held_.reset();
      if (spots.At(x, y).part == RowSpots::Part::kBack) {
        return Result::kLeft;
      }
      const std::optional<std::size_t> row = spots.RowAt(y);
      if (!row || *row >= sliders_.size()) {
        return Result::kNothing;
      }
      held_ = row;
      const bool marked = mark_ != *row;
      mark_ = *row;
      if (Set(*row, spots.ValueAt(*row, x, sliders_[*row].most))) {
        return Result::kChanged;
      }
      return marked ? Result::kMarked : Result::kNothing;
    }
    case core::InputEventKind::kTouchMove:
      if (!held_) {
        return Result::kNothing;
      }
      return Set(*held_, spots.ValueAt(*held_, x, sliders_[*held_].most)) ? Result::kChanged : Result::kNothing;
    case core::InputEventKind::kTouchLift: {
      if (!held_) {
        return Result::kNothing;
      }
      const std::size_t index = *held_;
      held_.reset();
      return Set(index, spots.ValueAt(index, x, sliders_[index].most)) ? Result::kChanged : Result::kNothing;
    }
    case core::InputEventKind::kPress:
    case core::InputEventKind::kRelease:
    case core::InputEventKind::kHold:
      return Result::kNothing;
  }
  return Result::kNothing;
}

}  // namespace bn::reader
