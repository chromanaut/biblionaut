#include "books/reading_calendar.h"

#include <algorithm>

#include "core/date_time.h"

namespace bn::reader {

void ReadingCalendar::Start(const core::DateTime& local, std::uint64_t now) noexcept {
  if (core::IsRealTime(local)) {
    localUs_ = kDayUs + std::uint64_t{core::SecondsSince2000(local)} * 1'000'000;
    anchorUs_ = now;
  }
}

std::uint64_t ReadingCalendar::LocalTime(std::uint64_t now) const noexcept {
  return localUs_ + (now > anchorUs_ ? now - anchorUs_ : 0);
}

void ReadingCalendar::ChooseGoal(std::uint8_t minutes) noexcept {
  if (Started() && std::ranges::find(kGoals, minutes) != kGoals.end()) {
    goalChanged_ = goalChanged_ || minutes != goalMinutes_ || !daysLoaded_;
    goalMinutes_ = minutes;
  }
}

ReadingCalendar::Day ReadingCalendar::DayAt(std::uint64_t now, std::size_t daysAgo,
                                            const Interval& active) const noexcept {
  if (!Started() || daysAgo >= kDays) {
    return {};
  }
  const auto today = LocalTime(now) / kDayUs;
  if (today <= daysAgo || today > kLastDay) {
    return {};
  }
  const auto number = static_cast<std::uint16_t>(today - daysAgo);
  const Record& record = days_[number % kDays];
  std::uint64_t timeUs = record.number == number ? record.timeUs : 0;
  // Adds the visit that is still open, with its pending time.
  if (active.qualifies) {
    if (record.number == number) {
      timeUs += record.pendingUs;
    }
    const auto start = LocalTime(active.since);
    const auto end = start + active.timeUs;
    const auto from = std::max(start, number * kDayUs);
    const auto to = std::min(end, (number + 1U) * kDayUs);
    if (to > from) {
      timeUs += to - from;
    }
  }
  return {.timeUs = std::min(timeUs, kDayUs), .number = number, .goalMinutes = goalMinutes_};
}

ReadingCalendar::Streak ReadingCalendar::Streak::Through(std::uint16_t today) const noexcept {
  if (last <= today) {
    return *this;
  }
  // The clock went back. The part of the run up to today stays, even if it is
  // longer than the days on record.
  const auto future = last - today;
  if (future >= length) {
    return {.longest = longest};
  }
  return {.last = today, .length = static_cast<std::uint16_t>(length - future), .longest = longest};
}

void ReadingCalendar::Streak::Include(std::uint16_t number) noexcept {
  if (number > last) {
    length = number == last + 1 ? static_cast<std::uint16_t>(length + 1) : 1;
    last = number;
    longest = std::max(longest, length);
  }
}

void ReadingCalendar::RestoreStreak(std::uint16_t last, std::uint16_t length, std::uint16_t longest) noexcept {
  const auto recent = streak_;
  if (last <= kLastDay && length != 0 && length <= last && length <= longest && longest <= kLastDay) {
    streak_ = {.last = last, .length = length, .longest = std::max(longest, recent.longest)};
    if (recent.last == 0) {
      // Keep the whole run until the next credit, even if it ends after today,
      // because the reader may still correct the clock.
      return;
    }
  } else {
    // The file has no valid streak. Start again from the recorded days, so that
    // days from the card can join the reading since startup.
    streak_ = {.longest = recent.longest};
  }
  // This also creates the streak for a file from older firmware.
  UpdateStreak(recent.last != 0 ? recent.last : static_cast<std::uint16_t>(localUs_ / kDayUs));
  if (recent.last == streak_.last) {
    streak_.length = std::max(streak_.length, recent.length);
  }
}

void ReadingCalendar::UpdateStreak(std::uint16_t through) noexcept {
  streak_ = streak_.Through(through);
  // The order of days_ is not the order of the dates, because the index wraps.
  std::array<std::uint16_t, kDays> dates{};
  for (std::size_t i = 0; i < days_.size(); ++i) {
    if (days_[i].timeUs != 0 && days_[i].number <= through) {
      dates[i] = days_[i].number;
    }
  }
  std::ranges::sort(dates);
  for (const auto date : dates) {
    streak_.Include(date);
  }
}

ReadingCalendar::Week ReadingCalendar::LastWeek(std::uint64_t now, const Interval& active) const noexcept {
  const auto today = DayAt(now, 0, active).number;
  if (today == 0) {
    return {};
  }
  auto streak = streak_.Through(today);
  Week week;
  // If the clock went back, an earlier run may be on record, so this looks at
  // all the days. Only the last seven count for the week.
  const auto span = today < streak_.last ? kDays : kWeekDays;
  for (std::size_t i = span; i > 0; --i) {
    const auto day = DayAt(now, i - 1, active);
    if (day.timeUs != 0) {
      if (i <= kWeekDays) {
        week.timeUs += day.timeUs;
        ++week.days;
      }
      streak.Include(day.number);
    }
  }
  week.current = streak.last + 1 >= today ? streak.length : 0;
  week.longest = streak.longest;
  return week;
}

void ReadingCalendar::AddInterval(const Interval& interval) noexcept {
  if (interval.timeUs == 0) {
    return;
  }
  auto at = LocalTime(interval.since);
  auto left = interval.timeUs;
  auto through = kLastDay;
  while (left != 0 && at / kDayUs <= kLastDay) {
    through = static_cast<std::uint16_t>(at / kDayUs);
    auto& day = days_[through % kDays];
    if (day.number != through) {
      day = {.number = through};
    }
    const auto part = std::min(left, kDayUs - at % kDayUs);
    day.pendingUs += static_cast<std::uint32_t>(part);
    left -= part;
    at += part;
  }
  if (interval.qualifies) {
    FinishIntervals(through);
  }
}

void ReadingCalendar::FinishIntervals(std::uint16_t through) noexcept {
  bool newDate = false;
  for (auto& day : days_) {
    if (through != 0 && day.pendingUs != 0) {
      newDate = newDate || day.number != streak_.last;
      // After a clock correction, the same hours of a day can count twice.
      day.timeUs = std::min(kDayUs, day.timeUs + day.pendingUs);
      daysChanged_ = true;
    }
    day.pendingUs = 0;
  }
  if (newDate) {
    UpdateStreak(through);
  }
}

void ReadingCalendar::ClearHistory() noexcept {
  days_ = {};
  streak_ = {};
  daysChanged_ = false;
}

}  // namespace bn::reader
