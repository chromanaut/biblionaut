#include "ui/controls.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace bn::ui {

ControlPage::ControlPage(std::span<Control> controls, MarkedBy markedBy) noexcept
    : controls_(controls.first(std::min(controls.size(), kMostControls))), markedBy_(markedBy) {}

bool ControlPage::Set(std::size_t index, std::int32_t value) noexcept {
  Control& control = controls_[index];
  const auto clamped = static_cast<std::uint16_t>(std::clamp<std::int32_t>(value, 0, control.most));
  if (clamped == control.value) {
    return false;
  }
  control.value = clamped;
  return true;
}

bool ControlPage::Step(std::int32_t by, bool around) noexcept {
  const Control& control = controls_[mark_];
  std::int32_t value = std::int32_t{control.value} + (by * control.step);
  if (around || control.kind == Control::Kind::kOption) {
    if (by > 0 && control.value >= control.most) {
      value = 0;
    } else if (by < 0 && control.value == 0) {
      value = control.most;
    }
  }
  return Set(mark_, value);
}

ControlPage::Result ControlPage::MoveMark(std::size_t by) noexcept {
  if (controls_.size() < 2) {
    return Result::kNothing;
  }
  mark_ = (mark_ + by) % controls_.size();
  return Result::kMarked;
}

ControlPage::Result ControlPage::Act(Action action) noexcept {
  if (controls_.empty()) {
    return action == Action::kBack || action == Action::kMenu ? Result::kLeft : Result::kNothing;
  }
  const bool changes = controls_.size() == 1 || markedBy_ == MarkedBy::kFinger;
  const auto step = [this](std::int32_t by, bool around = false) {
    return Step(by, around) ? Result::kChanged : Result::kNothing;
  };
  switch (action) {
    case Action::kNone:
    case Action::kSkipAhead:
    case Action::kSkipBack:
      return Result::kNothing;
    case Action::kPrevious:
      return changes ? step(1) : MoveMark(controls_.size() - 1);
    case Action::kNext:
      return changes ? step(-1) : MoveMark(1);
    case Action::kNextChapter:
      return step(1);
    case Action::kPreviousChapter:
      return step(-1);
    case Action::kSelect:
      return markedBy_ == MarkedBy::kFinger ? step(1, true) : MoveMark(1);
    case Action::kBack:
    case Action::kMenu:
      return Result::kLeft;
  }
  return Result::kNothing;
}

ControlPage::Result ControlPage::Finger(const core::InputEvent& event, std::int32_t x, std::int32_t y,
                                        const PartSpots& spots) noexcept {
  switch (event.kind) {
    case core::InputEventKind::kTouch: {
      held_.reset();
      if (spots.At(x, y).part == PartSpots::Part::kBack) {
        return Result::kLeft;
      }
      const std::optional<std::size_t> row = spots.RowAt(y);
      if (!row || *row >= controls_.size()) {
        return Result::kNothing;
      }
      const bool marked = mark_ != *row;
      mark_ = *row;
      if (controls_[*row].kind == Control::Kind::kOption) {
        return Step(1, true) ? Result::kChanged : (marked ? Result::kMarked : Result::kNothing);
      }
      const auto& track = spots.rows[*row];
      if (track.buttonGap > 0 && (x < track.from - track.buttonGap || x > track.to + track.buttonGap)) {
        // held_ stays empty, so the finger's moves and its lift change nothing.
        const int delta = x < track.from ? -1 : 1;
        if (Set(*row, controls_[*row].value + delta)) {
          return Result::kChanged;
        }
        return marked ? Result::kMarked : Result::kNothing;
      }
      held_ = row;
      if (Set(*row, spots.ValueAt(*row, x, controls_[*row].most))) {
        return Result::kChanged;
      }
      return marked ? Result::kMarked : Result::kNothing;
    }
    case core::InputEventKind::kTouchMove:
      if (!held_) {
        return Result::kNothing;
      }
      return Set(*held_, spots.ValueAt(*held_, x, controls_[*held_].most)) ? Result::kChanged : Result::kNothing;
    case core::InputEventKind::kTouchLift: {
      if (!held_) {
        return Result::kNothing;
      }
      const std::size_t index = *held_;
      held_.reset();
      return Set(index, spots.ValueAt(index, x, controls_[index].most)) ? Result::kChanged : Result::kNothing;
    }
    case core::InputEventKind::kTouchCancel:
      held_.reset();
      return Result::kNothing;
    case core::InputEventKind::kBezelTap:
    case core::InputEventKind::kBezelHold:
    case core::InputEventKind::kPress:
    case core::InputEventKind::kRelease:
    case core::InputEventKind::kHold:
      return Result::kNothing;
  }
  return Result::kNothing;
}

}  // namespace bn::ui
