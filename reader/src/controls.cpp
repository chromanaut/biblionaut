#include "reader/controls.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace bn::reader {

bool ControlSpots::BackAt(std::int32_t x, std::int32_t y) const noexcept {
  return back && y < barBottom && x >= width / 2;
}

std::optional<std::size_t> ControlSpots::RowAt(std::int32_t y) const noexcept {
  for (std::size_t index = 0; index < count && index < rows.size(); ++index) {
    if (y >= rows[index].top && y < rows[index].bottom) {
      return index;
    }
  }
  return std::nullopt;
}

std::uint16_t ControlSpots::ValueAt(std::size_t index, std::int32_t x, std::uint16_t most) const noexcept {
  if (index >= count || index >= rows.size()) {
    return 0;
  }
  const Row& row = rows[index];
  const std::int64_t length = std::max<std::int64_t>(std::int64_t{row.to} - row.from, 1);
  const std::int64_t along = std::clamp<std::int64_t>(std::int64_t{x} - row.from, 0, length);
  return static_cast<std::uint16_t>(((along * most) + (length / 2)) / length);
}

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
                                        const ControlSpots& spots) noexcept {
  switch (event.kind) {
    case core::InputEventKind::kTouch: {
      held_.reset();
      if (spots.BackAt(x, y)) {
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
