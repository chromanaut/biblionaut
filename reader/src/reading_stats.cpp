#include "reader/reading_stats.h"

#include <algorithm>

#include "core/date_time.h"
#include "epub/book_path.h"

namespace bn::reader {

void ReadingStats::StartCalendar(const core::DateTime& local, std::uint64_t now) noexcept {
  if (core::IsRealTime(local)) {
    localUs_ = kDayUs + std::uint64_t{core::SecondsSince2000(local)} * 1'000'000;
    anchorUs_ = now;
  }
}

std::uint64_t ReadingStats::LocalTime(std::uint64_t now) const noexcept {
  return localUs_ + (now > anchorUs_ ? now - anchorUs_ : 0);
}

void ReadingStats::ChooseGoal(std::uint8_t minutes) noexcept {
  if (HasCalendar() && std::ranges::find(kGoals, minutes) != kGoals.end()) {
    goalChanged_ = goalChanged_ || minutes != goalMinutes_ || !daysLoaded_;
    goalMinutes_ = minutes;
  }
}

ReadingStats::Day ReadingStats::DayAt(std::uint64_t now, std::size_t daysAgo) const noexcept {
  if (!HasCalendar() || daysAgo >= kDays) {
    return {};
  }
  const auto today = LocalTime(now) / kDayUs;
  if (today <= daysAgo || today > kLastDay) {
    return {};
  }
  const auto number = static_cast<std::uint16_t>(today - daysAgo);
  const Record& record = days_[number % kDays];
  std::uint64_t timeUs = record.number == number ? record.timeUs : 0;
  // Reading the figures between presses includes the active interval too.
  if (visit_ && visit_->since && visit_->Elapsed(now) >= kMinimumUs && visit_->elapsedUs < kMaximumUs) {
    if (record.number == number) {
      timeUs += record.pendingUs;
    }
    const auto start = LocalTime(*visit_->since);
    const auto end = start + std::min(visit_->Elapsed(now), kMaximumUs) - visit_->elapsedUs;
    const auto from = std::max(start, number * kDayUs);
    const auto to = std::min(end, (number + 1U) * kDayUs);
    if (to > from) {
      timeUs += to - from;
    }
  }
  return {.timeUs = std::min(timeUs, kDayUs), .number = number, .goalMinutes = goalMinutes_};
}

ReadingStats::Streak ReadingStats::Streak::Through(std::uint16_t today) const noexcept {
  if (last <= today) {
    return *this;
  }
  // A correction within the known run leaves a prefix that can exceed a week.
  const auto future = last - today;
  if (future >= length) {
    return {.longest = longest};
  }
  return {.last = today, .length = static_cast<std::uint16_t>(length - future), .longest = longest};
}

void ReadingStats::Streak::Include(std::uint16_t number) noexcept {
  if (number > last) {
    length = number == last + 1 ? static_cast<std::uint16_t>(length + 1) : 1;
    last = number;
    longest = std::max(longest, length);
  }
}

void ReadingStats::UpdateStreak(std::uint16_t through) noexcept {
  streak_ = streak_.Through(through);
  // A visit can qualify on both sides of midnight, including at the
  // wrap of the seven slots. Credit the dates in calendar order.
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

ReadingStats::Week ReadingStats::LastWeek(std::uint64_t now) const noexcept {
  const auto today = DayAt(now, 0).number;
  if (today == 0) {
    return {};
  }
  auto streak = streak_.Through(today);
  Week week;
  for (std::size_t i = kDays; i > 0; --i) {
    const auto day = DayAt(now, i - 1);
    if (day.timeUs != 0) {
      week.timeUs += day.timeUs;
      ++week.days;
      streak.Include(day.number);
    }
  }
  week.current = streak.last + 1 >= today ? streak.length : 0;
  week.longest = streak.longest;
  return week;
}

// Split only the credited part of this visible interval at local midnight.
// Time spent in a menu, even across midnight, belongs to neither day.
void ReadingStats::AddInterval(std::uint64_t since, std::uint64_t elapsed, std::uint64_t previous) noexcept {
  if (previous >= kMaximumUs || elapsed <= previous) {
    return;
  }
  auto at = LocalTime(since);
  auto left = std::min(elapsed, kMaximumUs) - previous;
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
  if (elapsed >= kMinimumUs) {
    FinishIntervals(through);
  }
}

void ReadingStats::FinishIntervals(std::uint16_t through) noexcept {
  bool newDate = false;
  for (auto& day : days_) {
    if (through != 0 && day.pendingUs != 0) {
      newDate = newDate || day.number != streak_.last;
      // A clock correction can repeat part of a date across restarts.
      day.timeUs = std::min(kDayUs, day.timeUs + day.pendingUs);
      daysChanged_ = true;
    }
    day.pendingUs = 0;
  }
  if (newDate) {
    UpdateStreak(through);
  }
}

void ReadingStats::OpenBook(std::string_view name, const epub::BundleBook& book) noexcept {
  const auto hash = epub::PathHash(name);
  auto found = std::ranges::find_if(books_, [&](const Book& saved) {
    return saved.name == hash && saved.bytes == book.epubBytes && saved.directory == book.epubDirectoryChecksum;
  });
  if (found == books_.end()) {
    found = books_.end() - 1;
    *found = {.name = hash, .bytes = book.epubBytes, .directory = book.epubDirectoryChecksum, .totals = {}};
  }
  std::rotate(books_.begin(), found, found + 1);
  open_ = true;
}

bool ReadingStats::CheckpointDue() const noexcept {
  // A forced save from the library can include a visit that has yet to end.
  const auto& book = books_.front();
  return open_ && book.totals.timeUs >= book.attemptedUs && book.totals.timeUs - book.attemptedUs >= kCheckpointUs;
}

void ReadingStats::CloseBook(std::uint64_t now) noexcept {
  EndPage(now);
  open_ = false;
}

std::uint64_t ReadingStats::Visit::Elapsed(std::uint64_t now) const noexcept {
  // A press queued during refresh can predate the page it turns.
  return elapsedUs + (since && now > *since ? now - *since : 0);
}

void ReadingStats::Visit::AddTo(Totals& totals, std::uint64_t now, bool forward, std::uint64_t skipUs) const noexcept {
  const auto elapsed = Elapsed(now);
  const auto credited = std::min(elapsed, kMaximumUs);
  if (credited < skipUs + kMinimumUs) {
    return;
  }
  ++totals.pages;
  totals.timeUs += credited - skipUs;
  totals.characters += characters;
  if (forward && skipUs == 0 && elapsed <= kMaximumUs && characters != 0) {
    totals.paceTimeUs += elapsed;
    totals.paceCharacters += characters;
  }
}

void ReadingStats::Pause(std::uint64_t now) noexcept {
  if (visit_ && visit_->since) {
    const auto since = *visit_->since;
    const auto previous = visit_->elapsedUs;
    visit_->elapsedUs = visit_->Elapsed(now);
    visit_->since.reset();
    auto& book = books_.front();
    if (visit_->last && visit_->elapsedUs >= kMinimumUs && !book.finished) {
      book.finished = true;
    }
    if (HasCalendar()) {
      AddInterval(since, visit_->elapsedUs, previous);
    }
  }
}

void ReadingStats::Resume(std::uint64_t now) noexcept {
  if (visit_ && !visit_->since) {
    visit_->since = now;
  }
}

void ReadingStats::BeginPage(std::uint64_t now, std::uint32_t characters, bool last) noexcept {
  visit_ = Visit{.last = last, .characters = characters, .since = now};
}

void ReadingStats::EndPage(std::uint64_t now, bool forward) noexcept {
  Pause(now);
  if (visit_) {
    visit_->AddTo(session_, now, forward);
    visit_->AddTo(books_.front().totals, now, forward, visit_->bookStartUs);
    if (HasCalendar() && visit_->elapsedUs < kMinimumUs) {
      FinishIntervals(0);
    }
    visit_.reset();
  }
}

ReadingStats::Lifetime ReadingStats::AllBooks(const Totals& session) const noexcept {
  auto finished = lifetime_.finished;
  for (const auto& book : books_) {
    if (book.finished && !book.counted) {
      ++finished;
    }
  }
  return {.timeUs = lifetime_.timeUs + session.timeUs, .pages = lifetime_.pages + session.pages, .finished = finished};
}

ReadingStats::Snapshot ReadingStats::Read(std::uint64_t now) const noexcept {
  Snapshot result{.session = session_, .book = open_ ? books_.front().totals : Totals{}};
  if (visit_) {
    visit_->AddTo(result.session, now, false);
    visit_->AddTo(result.book, now, false, visit_->bookStartUs);
  }
  result.lifetime = AllBooks(result.session);
  if (visit_ && visit_->last && !books_.front().finished && visit_->Elapsed(now) >= kMinimumUs) {
    ++result.lifetime.finished;
  }
  return result;
}

}  // namespace bn::reader
