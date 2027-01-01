#include "books/reading_stats.h"

#include <algorithm>

#include "epub/book_path.h"

namespace bn::reader {

namespace {

// The unit of Book::recentCharacters.
constexpr std::uint64_t kCharacterUnit = 1U << 16U;
// Each visit reduces the weight of the earlier visits by one part in kWeight.
constexpr std::uint32_t kWeight = 8;
constexpr std::uint64_t kMostCharacters = std::uint64_t{UINT32_MAX} * kCharacterUnit * kWeight;
static_assert(ReadingStats::kMaximumUs * kWeight <= UINT32_MAX);

template <typename T>
T Discount(T value) noexcept {
  return value - (value + kWeight - 1) / kWeight;
}

}  // namespace

void ReadingStats::Book::Sample(std::uint64_t timeUs, std::uint32_t characters) noexcept {
  recentTimeUs = Discount(recentTimeUs) + static_cast<std::uint32_t>(timeUs);
  recentCharacters = Discount(recentCharacters) + characters * kCharacterUnit;
  if (unsavedSamples < UINT8_MAX) {
    ++unsavedSamples;
  }
}

void ReadingStats::Book::RestorePace(const Totals& saved, std::uint32_t timeUs, std::uint64_t characters) noexcept {
  if (saved.paceTimeUs == 0) {
    return;
  }
  if (timeUs < kMinimumUs || timeUs > kWeight * kMaximumUs || timeUs > saved.paceTimeUs ||
      characters < kCharacterUnit || characters > kMostCharacters ||
      characters / kCharacterUnit > saved.paceCharacters) {
    // A record from older firmware has no recent pace. Use the average, with at
    // most the weight of one page.
    const auto pace = saved.paceTimeUs / saved.paceCharacters;
    if (pace == 0 || pace > kMaximumUs) {
      return;
    }
    timeUs = static_cast<std::uint32_t>(std::min(saved.paceTimeUs, kMaximumUs));
    characters = (timeUs * kCharacterUnit + pace / 2) / pace;
  }
  // If the first read failed, the book already has newer visits in memory.
  // Reduce the saved sums once for each of them. unsavedSamples stops at
  // UINT8_MAX, which limits this loop.
  for (std::uint8_t i = 0; i < unsavedSamples; ++i) {
    timeUs = Discount(timeUs);
    characters = Discount(characters);
  }
  recentTimeUs += timeUs;
  recentCharacters += characters;
}

std::uint32_t ReadingStats::Book::RecentPace() const noexcept {
  if (recentCharacters == 0) {
    return 0;
  }
  return static_cast<std::uint32_t>((recentTimeUs * kCharacterUnit + recentCharacters / 2) / recentCharacters);
}

std::uint64_t ReadingStats::Snapshot::PaceUsPerCharacter() const noexcept {
  if (recentUsPerCharacter != 0) {
    return recentUsPerCharacter;
  }
  return book.paceCharacters == 0 ? 0 : book.paceTimeUs / book.paceCharacters;
}

ReadingCalendar::Interval ReadingStats::ActiveInterval(std::uint64_t now) const noexcept {
  if (!visit_ || !visit_->since || visit_->elapsedUs >= kMaximumUs) {
    return {};
  }
  const auto elapsed = visit_->Elapsed(now);
  return {.since = *visit_->since,
          .timeUs = std::min(elapsed, kMaximumUs) - visit_->elapsedUs,
          .qualifies = elapsed >= kMinimumUs};
}

ReadingStats::Day ReadingStats::DayAt(std::uint64_t now, std::size_t daysAgo) const noexcept {
  return calendar_.DayAt(now, daysAgo, ActiveInterval(now));
}

ReadingStats::Week ReadingStats::LastWeek(std::uint64_t now) const noexcept {
  return calendar_.LastWeek(now, ActiveInterval(now));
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

void ReadingStats::ClearBook() noexcept {
  auto& book = books_.front();
  book.totals = {};
  book.recentTimeUs = 0;
  book.recentCharacters = 0;
  book.unsavedSamples = 0;
  book.attemptedUs = 0;
  if (visit_) {
    visit_->bookStartUs = std::min(visit_->elapsedUs, kMaximumUs);
  }
}

void ReadingStats::ClearHistory() noexcept {
  lifetime_ = {};
  savedLifetimeUs_ = 0;
  session_ = {};
  calendar_.ClearHistory();
  auto& current = books_.front();
  current = {
      .name = current.name, .bytes = current.bytes, .directory = current.directory, .totals = {}, .loaded = true};
  std::fill(books_.begin() + 1, books_.end(), Book{});
  if (visit_) {
    visit_->elapsedUs = 0;
    visit_->bookStartUs = 0;
  }
}

bool ReadingStats::CheckpointDue() const noexcept {
  // attemptedUs can be larger than the totals, because a forced save includes
  // the visit that is still open.
  const auto& book = books_.front();
  return open_ && book.totals.timeUs >= book.attemptedUs && book.totals.timeUs - book.attemptedUs >= kCheckpointUs;
}

void ReadingStats::CloseBook(std::uint64_t now) noexcept {
  EndPage(now);
  open_ = false;
}

std::uint64_t ReadingStats::Visit::Elapsed(std::uint64_t now) const noexcept {
  // `now` can be earlier than `since`, if the press came during the refresh.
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
    if (HasCalendar()) {
      calendar_.AddInterval(ActiveInterval(now));
    }
    visit_->elapsedUs = visit_->Elapsed(now);
    visit_->since.reset();
    auto& book = books_.front();
    if (visit_->last && visit_->elapsedUs >= kMinimumUs && book.finish == Finish::kNone) {
      book.finish = Finish::kPending;
    }
  }
}

void ReadingStats::Resume(std::uint64_t now) noexcept {
  if (visit_ && !visit_->since) {
    visit_->since = now;
  }
}

void ReadingStats::PassEnd() noexcept {
  auto& book = books_.front();
  if (visit_ && visit_->last && book.finish == Finish::kNone) {
    book.finish = Finish::kPending;
  }
}

void ReadingStats::BeginPage(std::uint64_t now, std::uint32_t characters, bool last) noexcept {
  visit_ = Visit{.last = last, .characters = characters, .since = now};
}

void ReadingStats::EndPage(std::uint64_t now, bool forward) noexcept {
  Pause(now);
  if (visit_) {
    visit_->AddTo(session_, now, forward);
    auto& book = books_.front();
    const auto before = book.totals.paceTimeUs;
    visit_->AddTo(book.totals, now, forward, visit_->bookStartUs);
    if (book.totals.paceTimeUs != before) {
      book.Sample(visit_->elapsedUs, visit_->characters);
    }
    if (HasCalendar() && visit_->elapsedUs < kMinimumUs) {
      calendar_.DiscardPending();
    }
    visit_.reset();
  }
}

ReadingStats::Lifetime ReadingStats::AllBooks(const Totals& session) const noexcept {
  auto finished = lifetime_.finished;
  for (const auto& book : books_) {
    if (book.finish == Finish::kPending) {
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
  if (open_) {
    result.recentUsPerCharacter = books_.front().RecentPace();
  }
  result.lifetime = AllBooks(result.session);
  if (visit_ && visit_->last && books_.front().finish == Finish::kNone && visit_->Elapsed(now) >= kMinimumUs) {
    ++result.lifetime.finished;
  }
  return result;
}

}  // namespace bn::reader
