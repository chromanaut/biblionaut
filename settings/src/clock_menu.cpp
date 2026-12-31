#include "settings/clock_menu.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>

#include "core/date_time.h"
#include "core/wall_clock.h"
#include "ui/menu.h"

namespace bn::reader {
namespace {

std::string Number(std::uint16_t value) { return value < 10 ? "0" + std::to_string(value) : std::to_string(value); }

std::string ToMinute(const core::DateTime& time) { return {core::TextOfTime(time).data(), 16}; }

}  // namespace

void ClockMenu::Open(core::WallClock& clock) noexcept {
  // A build's lower bound can fall partway through a minute. Start at the
  // first whole minute the clock accepts, even when that is the next day.
  earliest_ = clock.Earliest();
  if (earliest_.second != 0) {
    earliest_ = core::TimeAfter2000(core::SecondsSince2000(earliest_) + 60 - earliest_.second);
  }
  const auto now = clock.Read();
  draft_ = std::max(earliest_, now.value_or(earliest_));
  draft_.second = 0;
  status_ = now ? core::WallClockStatus::kOk : now.error();
  attempted_ = false;
}

std::string ClockMenu::Title(std::uint16_t list) {
  switch (list) {
    case kSetup:
      return "Date and time";
    case kYear:
      return "Year";
    case kMonth:
      return "Month";
    case kDay:
      return "Day";
    case kHour:
      return "Hour (24-hour)";
    case kMinute:
      return "Minute";
    default:
      return {};
  }
}

std::uint16_t ClockMenu::First(std::uint16_t list) const noexcept {
  if (list == kYear) {
    return earliest_.year;
  }
  return list == kMonth || list == kDay ? 1 : 0;
}

std::uint16_t ClockMenu::Value(std::uint16_t list) const noexcept {
  switch (list) {
    case kYear:
      return draft_.year;
    case kMonth:
      return draft_.month;
    case kDay:
      return draft_.day;
    case kHour:
      return draft_.hour;
    case kMinute:
      return draft_.minute;
    default:
      return 0;
  }
}

std::size_t ClockMenu::Count(std::uint16_t list) const noexcept {
  switch (list) {
    case kSetup:
      return kSave + 1;
    case kYear:
      return core::kLastYear - earliest_.year + 1U;
    case kMonth:
      return 12;
    case kDay:
      return core::DaysInMonth(draft_.year, draft_.month);
    case kHour:
      return 24;
    case kMinute:
      return 60;
    default:
      return 0;
  }
}

ui::MenuItem ClockMenu::ItemAt(std::uint16_t list, std::size_t index) const noexcept {
  if (list == kSetup) {
    if (index == kSave) {
      return {.kind = draft_ < earliest_ ? ui::MenuItem::Kind::kText : ui::MenuItem::Kind::kAction};
    }
    return {.kind = ui::MenuItem::Kind::kList, .list = static_cast<std::uint16_t>(kYear + index)};
  }
  return {.kind = ui::MenuItem::Kind::kOption, .current = First(list) + index == Value(list)};
}

ui::MenuText ClockMenu::TextAt(std::uint16_t list, std::size_t index) const {
  if (list != kSetup) {
    return {.label = Number(static_cast<std::uint16_t>(First(list) + index))};
  }
  if (index != kSave) {
    const auto field = static_cast<std::uint16_t>(kYear + index);
    return {.label = Title(field), .value = Number(Value(field)), .opens = true};
  }
  if (draft_ < earliest_) {
    return {.label = "Time too early", .value = "Earliest " + ToMinute(earliest_)};
  }
  // What went wrong takes the place of the time, which the rows above show too.
  ui::MenuText row{.label = "Set clock", .value = ToMinute(draft_)};
  if (status_ == core::WallClockStatus::kBadTime) {
    row.value = "Invalid time";
  } else if (status_ == core::WallClockStatus::kNoAnswer) {
    row.value = "No answer";
  } else if (status_ == core::WallClockStatus::kNotSet) {
    row.value = attempted_ ? "Save failed" : "Not set";
  }
  return row;
}

ui::MenuAfter ClockMenu::Choose(core::WallClock& clock, std::uint16_t list, std::size_t index) noexcept {
  if (index >= Count(list)) {
    return ui::MenuAfter::kStay;
  }
  if (list == kSetup) {
    if (index != kSave || draft_ < earliest_) {
      return ui::MenuAfter::kStay;
    }
    attempted_ = true;
    status_ = clock.Set(draft_);
    return status_ == core::WallClockStatus::kOk ? ui::MenuAfter::kUp : ui::MenuAfter::kStay;
  }
  const auto value = static_cast<std::uint16_t>(First(list) + index);
  switch (list) {
    case kYear:
      draft_.year = value;
      break;
    case kMonth:
      draft_.month = static_cast<std::uint8_t>(value);
      break;
    case kDay:
      draft_.day = static_cast<std::uint8_t>(value);
      break;
    case kHour:
      draft_.hour = static_cast<std::uint8_t>(value);
      break;
    case kMinute:
      draft_.minute = static_cast<std::uint8_t>(value);
      break;
    default:
      return ui::MenuAfter::kStay;
  }
  draft_.day = std::min(draft_.day, core::DaysInMonth(draft_.year, draft_.month));
  if (attempted_) {
    status_ = core::WallClockStatus::kOk;
    attempted_ = false;
  }
  return ui::MenuAfter::kUp;
}

}  // namespace bn::reader
