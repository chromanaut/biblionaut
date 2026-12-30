#include "ui/menu.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>

#include "ui/actions.h"

namespace bn::ui {

std::int32_t MenuRoom::RowHeight(const MenuItem& item) const noexcept {
  const std::int32_t height = row + (item.second ? second : 0) + (item.third ? second : 0) + (item.bar ? bar : 0);
  return item.figure ? height : std::max(height, item.tall ? 2 * least : least);
}

void Menu::Open(std::uint16_t top) noexcept {
  depth_ = 0;
  EndTurn();
  Enter(top);
}

void Menu::Enter(std::uint16_t list) noexcept {
  if (depth_ == kMostDepth) {
    return;
  }
  Level& level = levels_[depth_++];
  level.list = list;
  level.mark = source_.MenuMark(list);
}

std::size_t MenuSource::MenuMark(std::uint16_t list) const {
  const std::size_t count = MenuCount(list);
  for (std::size_t index = 0; index < count; ++index) {
    const MenuItem item = MenuItemAt(list, index);
    if (item.kind == MenuItem::Kind::kOption && item.current) {
      return index;
    }
  }
  return 0;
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

void Menu::MarkAt(std::size_t index) noexcept {
  if (!IsOpen()) {
    return;
  }
  levels_[depth_ - 1].mark = index;
  Hold();
}

void Menu::Hold() noexcept {
  Level& level = levels_[depth_ - 1];
  const std::size_t count = source_.MenuCount(level.list);
  if (level.mark >= count) {
    level.mark = count == 0 ? 0 : count - 1;
  }
}

Menu::Result Menu::Act(Action action) noexcept {
  const std::optional<Turn> turned = std::exchange(turned_, std::nullopt);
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
      if (!source_.MenuProse(level.list)) {
        if (count < 2) {
          return Result::kNothing;
        }
        level.mark = action == Action::kNext ? (level.mark + 1) % count : (level.mark + count - 1) % count;
        return Result::kMoved;
      }
      // Prose has no mark, so next and previous also turn its pages.
      [[fallthrough]];
    case Action::kNextChapter:
    case Action::kPreviousChapter: {
      const Page shown = ShownPage();
      if (shown.pages < 2) {
        return Result::kNothing;
      }
      const bool forward = action == Action::kNext || action == Action::kNextChapter;
      turned_ = Turn{.from = level.mark, .hold = forward ? Action::kSkipAhead : Action::kSkipBack};
      level.mark = forward ? shown.after : shown.before;
      return Result::kMoved;
    }
    case Action::kSkipAhead:
    case Action::kSkipBack:
      return turned && turned->hold == action ? Skip(turned->from, action == Action::kSkipAhead) : Result::kNothing;
    case Action::kSelect:
      return ActOnMark();
    case Action::kBack:
      return Up() ? Result::kClosed : Result::kLeft;
    case Action::kMenu:
      Close();
      return Result::kClosed;
  }
  return Result::kNothing;
}

Menu::Result Menu::Skip(std::size_t from, bool ahead) noexcept {
  std::size_t& mark = levels_[depth_ - 1].mark;
  const std::size_t was = mark;
  // Count from the page before the press, because the press can wrap around the
  // list.
  MarkAt(from);
  Page page = ShownPage();
  if (!page.Skips()) {
    mark = was;
    return Result::kNothing;
  }
  for (std::size_t turn = 0; turn < kSkipPages && page.number != (ahead ? page.pages - 1 : 0); ++turn) {
    mark = ahead ? page.after : page.before;
    page = ShownPage();
  }
  mark = page.first;
  return mark == was ? Result::kNothing : Result::kMoved;
}

Menu::Result Menu::ActOnMark() noexcept {
  const Level& level = levels_[depth_ - 1];
  if (source_.MenuCount(level.list) == 0) {
    return Result::kNothing;
  }
  const MenuItem item = source_.MenuItemAt(level.list, level.mark);
  if (item.kind == MenuItem::Kind::kText) {
    return Result::kNothing;
  }
  if (item.kind == MenuItem::Kind::kList) {
    if (depth_ == kMostDepth) {
      return Result::kNothing;
    }
    Enter(item.list);
    return Result::kEntered;
  }
  return Follow(source_.MenuChoose(level.list, level.mark));
}

Menu::Result Menu::Follow(MenuAfter after) noexcept {
  switch (after) {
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

Menu::Result Menu::Tap(MenuTap tap) noexcept {
  EndTurn();
  if (!IsOpen()) {
    return Result::kNothing;
  }
  Hold();
  Level& level = levels_[depth_ - 1];
  if (tap.depth != depth_ || tap.list != level.list) {
    return Result::kNothing;
  }
  const std::size_t count = source_.MenuCount(level.list);
  switch (tap.kind) {
    case MenuTap::Kind::kNothing:
    case MenuTap::Kind::kTab:
    case MenuTap::Kind::kDetail:
      return Result::kNothing;
    case MenuTap::Kind::kItem: {
      if (tap.index >= count || source_.MenuItemAt(level.list, tap.index).kind == MenuItem::Kind::kText) {
        return Result::kNothing;
      }
      const std::size_t was = level.mark;
      level.mark = tap.index;
      // ActOnMark() returns kNothing for an item that would open a list deeper
      // than kMostDepth. The mark has still moved.
      const Result result = ActOnMark();
      return result == Result::kNothing && tap.index != was ? Result::kMoved : result;
    }
    case MenuTap::Kind::kSwitch:
      if (tap.index >= count) {
        return Result::kNothing;
      }
      level.mark = tap.index;
      return Follow(source_.MenuToggle(level.list, tap.index));
    case MenuTap::Kind::kBack:
      return Up() ? Result::kClosed : Result::kLeft;
    case MenuTap::Kind::kTitleDetail:
      return Follow(source_.MenuChooseDetail(level.list));
    case MenuTap::Kind::kEarlier:
    case MenuTap::Kind::kLater:
      if (tap.index >= count || tap.index == level.mark) {
        return Result::kNothing;
      }
      level.mark = tap.index;
      return Result::kMoved;
  }
  return Result::kNothing;
}

Menu::Page Menu::PageIn(const MenuRoom& room) const noexcept {
  Page shown;
  if (!IsOpen()) {
    return shown;
  }
  const std::uint16_t list = List();
  const std::size_t count = source_.MenuCount(list);
  const std::size_t mark = Mark();
  const bool allSecond = source_.MenuAllSecond(list);
  const bool prose = source_.MenuProse(list);
  if (count != 0 && (prose ? room.line > 0 : room.row > 0 && (allSecond || source_.MenuSingleLine(list)))) {
    // room.most limits the areas for a finger. Prose has none, so only the
    // height limits its lines.
    const std::int32_t row = prose ? room.line : room.RowHeight({.second = allSecond});
    const std::int32_t space = prose ? room.proseSpace : 0;
    const std::size_t most = prose ? SIZE_MAX : room.most;
    const auto rows = [row, space, most](std::int32_t height) {
      return std::min(most, static_cast<std::size_t>(std::max<std::int32_t>(height - space, 0) / row));
    };
    if (count <= rows(room.whole)) {
      shown.count = count;
      return shown;
    }
    const std::size_t perPage = std::max<std::size_t>(1, rows(room.footed));
    shown.pages = 1 + (count - 1) / perPage;
    shown.number = std::min(mark, count - 1) / perPage;
    shown.first = shown.number * perPage;
    shown.count = std::min(perPage, count - shown.first);
    shown.before = shown.first == 0 ? (shown.pages - 1) * perPage : shown.first - perPage;
    shown.after = shown.number + 1 == shown.pages ? 0 : shown.first + perPage;
    return shown;
  }
  // A heading is on the same page as the row under it. `group` is the last item
  // with a heading that height() has measured.
  std::optional<std::size_t> group;
  const auto height = [this, list, &room, &group](std::size_t index) {
    const MenuItem item = source_.MenuItemAt(list, index);
    if (item.heading) {
      group = index;
    }
    return room.RowHeight(item) + (item.heading ? room.heading : 0);
  };
  // First, try to fit every row on one page without a foot.
  std::int64_t all = 0;
  std::size_t fits = 0;
  for (; fits < count && fits < room.most; ++fits) {
    all += height(fits);
    if (all > room.whole) {
      break;
    }
  }
  if (fits == count) {
    shown.count = count;
    return shown;
  }
  // Otherwise, divide the list into pages with a foot. Each has at least one
  // row.
  const bool repeats = source_.MenuRepeatsHeadings(list);
  group.reset();
  std::size_t first = 0;
  std::size_t before = 0;
  std::size_t number = 0;
  bool found = false;
  while (first < count) {
    std::int64_t used = height(first);
    std::optional<std::size_t> heading;
    if (repeats && group && *group != first && used + room.heading <= room.footed) {
      heading = group;
      used += room.heading;
    }
    std::size_t end = first + 1;
    while (end < count && end - first < room.most) {
      used += height(end);
      if (used > room.footed) {
        break;
      }
      ++end;
    }
    if (found && number == shown.number + 1) {
      shown.after = first;
    }
    if (mark >= first && mark < end) {
      shown.first = first;
      shown.count = end - first;
      shown.number = number;
      shown.before = before;
      shown.heading = heading;
      found = true;
    }
    before = first;
    first = end;
    ++number;
  }
  shown.pages = number;
  if (shown.number == 0) {
    shown.before = before;  // Wrap around to the last page.
  }
  return shown;
}

}  // namespace bn::ui
