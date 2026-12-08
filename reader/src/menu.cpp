#include "reader/menu.h"

#include <cstddef>
#include <cstdint>

#include "reader/actions.h"

namespace bn::reader {

void Menu::Open(std::uint16_t top) noexcept {
  depth_ = 0;
  Enter(top);
}

void Menu::Enter(std::uint16_t list) noexcept {
  if (depth_ == kMostDepth) {
    return;
  }
  Level& level = levels_[depth_++];
  level.list = list;
  level.mark = 0;
  // Puts the mark on the option in force, if the list has one.
  const std::size_t count = source_.MenuCount(list);
  for (std::size_t index = 0; index < count; ++index) {
    const MenuItem item = source_.MenuItemAt(list, index);
    if (item.kind == MenuItem::Kind::kOption && item.current) {
      level.mark = index;
      break;
    }
  }
}

bool Menu::Up() noexcept {
  if (depth_ > 0) {
    --depth_;
  }
  if (depth_ == 0) {
    return true;
  }
  Hold();
  return false;
}

void Menu::Hold() noexcept {
  Level& level = levels_[depth_ - 1];
  const std::size_t count = source_.MenuCount(level.list);
  if (level.mark >= count) {
    level.mark = count == 0 ? 0 : count - 1;
  }
}

Menu::Result Menu::Act(Action action) noexcept {
  if (!IsOpen()) {
    return Result::kNothing;
  }
  Hold();
  Level& level = levels_[depth_ - 1];
  const std::size_t count = source_.MenuCount(level.list);
  switch (action) {
    case Action::kNone:
      return Result::kNothing;
    case Action::kNext:
    case Action::kPrevious:
      if (count < 2) {
        return Result::kNothing;
      }
      level.mark = action == Action::kNext ? (level.mark + 1) % count : (level.mark + count - 1) % count;
      return Result::kMoved;
    case Action::kSelect:
    case Action::kNextChapter: {
      if (count == 0) {
        return Result::kNothing;
      }
      const MenuItem item = source_.MenuItemAt(level.list, level.mark);
      if (item.kind == MenuItem::Kind::kList) {
        if (depth_ == kMostDepth) {
          return Result::kNothing;
        }
        Enter(item.list);
        return Result::kEntered;
      }
      switch (source_.MenuChoose(level.list, level.mark)) {
        case MenuAfter::kStay:
          Hold();
          return Result::kChosen;
        case MenuAfter::kUp:
          return Up() ? Result::kClosed : Result::kChosen;
        case MenuAfter::kClose:
          Close();
          return Result::kClosed;
      }
      return Result::kChosen;
    }
    case Action::kBack:
    case Action::kPreviousChapter:
      return Up() ? Result::kClosed : Result::kLeft;
    case Action::kMenu:
      Close();
      return Result::kClosed;
  }
  return Result::kNothing;
}

std::size_t Menu::FirstShown(std::size_t rows) const noexcept {
  if (!IsOpen() || rows == 0) {
    return 0;
  }
  return (Mark() / rows) * rows;
}

}  // namespace bn::reader
