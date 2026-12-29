#include <algorithm>
#include <string>

#include "core/endian.h"
#include "reader/card_paths.h"
#include "reader/reading_stats.h"

namespace bn::reader {

namespace {

constexpr std::size_t kAtFinished = 6;
constexpr std::size_t kAtBytes = 12;
constexpr std::size_t kAtDirectory = 16;
constexpr std::size_t kAtTime = 20;
constexpr std::size_t kAtPages = 28;
constexpr std::size_t kAtCharacters = 36;
constexpr std::size_t kAtPaceTime = 44;
constexpr std::size_t kAtPaceCharacters = 52;

std::string StatsPath(std::string_view name) {
  std::string path(kStatsFolder);
  path += '/';
  path += BundleName(BookPath(name));
  return path;
}

constexpr std::size_t kAtGoal = 6;
constexpr std::size_t kAtDays = 12;
constexpr std::size_t kDayBytes = 10;
constexpr std::size_t kAtLast = kAtDays + ReadingStats::kDays * kDayBytes;
constexpr std::size_t kAtLength = kAtLast + 2;
constexpr std::size_t kAtLongest = kAtLength + 2;
// Shared by all three formats. Older files belong to generation zero.
constexpr std::size_t kAtGeneration = 88;
static_assert(kAtLongest + 2 <= kAtGeneration && kAtGeneration + 4 <= core::kSlotAtChecksum);

constexpr std::size_t kLifetimeTime = 12;
constexpr std::size_t kLifetimePages = 20;
constexpr std::size_t kLifetimeFinished = 28;

std::string LifetimePath() { return std::string(kStatsFolder) + "/lifetime"; }
std::string DailyPath() { return std::string(kStatsFolder) + "/daily"; }

}  // namespace

bool ReadingStats::LifetimeFile::Load(ReadingStats& stats) noexcept {
  if (stats.lifetimeLoaded_) {
    return true;
  }
  const auto status = file_.Read(LifetimePath(), slot_);
  if (status == core::SlotStatus::kStoreFailed) {
    return false;
  }
  stats.lifetimeLoaded_ = true;
  if (status == core::SlotStatus::kOk) {
    stats.generation_ = core::LoadLe32(slot_, kAtGeneration);
    stats.lifetime_.timeUs = core::LoadLe64(slot_, kLifetimeTime);
    stats.lifetime_.pages = core::LoadLe64(slot_, kLifetimePages);
    stats.lifetime_.finished += core::LoadLe64(slot_, kLifetimeFinished);
    stats.savedLifetimeUs_ = stats.lifetime_.timeUs;
  }
  return true;
}

bool ReadingStats::LifetimeFile::Save(ReadingStats& stats, bool force, std::uint64_t now) noexcept {
  if (!Load(stats)) {
    return false;
  }
  const auto totals = force ? stats.Read(now).lifetime : stats.AllBooks(stats.session_);
  if (totals.timeUs == stats.savedLifetimeUs_) {
    return true;
  }
  if (!Write(totals, stats.generation_)) {
    return false;
  }
  stats.savedLifetimeUs_ = totals.timeUs;
  return true;
}

bool ReadingStats::LifetimeFile::Reset(ReadingStats& stats) noexcept {
  // Commit one slot before dropping anything in memory. Older book and
  // daily slots no longer match, even on a card with thousands of books.
  if (!Load(stats) || stats.generation_ == UINT32_MAX || !Write({}, stats.generation_ + 1)) {
    return false;
  }
  ++stats.generation_;
  stats.lifetime_ = {};
  stats.savedLifetimeUs_ = 0;
  stats.session_ = {};
  stats.days_ = {};
  stats.streak_ = {};
  stats.daysChanged_ = false;
  auto& current = stats.books_.front();
  current = {
      .name = current.name, .bytes = current.bytes, .directory = current.directory, .totals = {}, .loaded = true};
  std::fill(stats.books_.begin() + 1, stats.books_.end(), Book{});
  if (stats.visit_) {
    stats.visit_->elapsedUs = 0;
    stats.visit_->bookStartUs = 0;
  }
  return true;
}

bool ReadingStats::LifetimeFile::Write(const Lifetime& totals, std::uint32_t generation) noexcept {
  const auto made = core::MakeDirectories(storage_, kStatsFolder);
  if (made != core::StorageStatus::kOk && made != core::StorageStatus::kExists) {
    return false;
  }
  slot_.fill(0);
  core::StoreLe64(slot_, kLifetimeTime, totals.timeUs);
  core::StoreLe64(slot_, kLifetimePages, totals.pages);
  core::StoreLe64(slot_, kLifetimeFinished, totals.finished);
  core::StoreLe32(slot_, kAtGeneration, generation);
  return file_.Write(LifetimePath(), slot_) == core::SlotStatus::kOk;
}

bool ReadingStats::DailyFile::Load(ReadingStats& stats) noexcept {
  if (stats.daysLoaded_ || !stats.HasCalendar()) {
    return true;
  }
  const auto status = file_.Read(DailyPath(), slot_);
  if (status == core::SlotStatus::kStoreFailed) {
    return false;
  }
  stats.daysLoaded_ = true;
  if (status == core::SlotStatus::kNone) {
    return true;
  }
  const auto goal = slot_[kAtGoal];
  if (!stats.goalChanged_ && std::ranges::find(kGoals, goal) != kGoals.end()) {
    stats.goalMinutes_ = goal;
  }
  // The goal is a preference and survives a history reset.
  if (core::LoadLe32(slot_, kAtGeneration) != stats.generation_) {
    return true;
  }
  // A failed read can leave new reading in memory. Merge it just once.
  for (std::size_t i = 0; i < kDays; ++i) {
    const auto at = kAtDays + i * kDayBytes;
    const auto number = core::LoadLe16(slot_, at);
    const auto timeUs = core::LoadLe64(slot_, at + 2);
    auto& day = stats.days_[i];
    if (number != 0 && number <= kLastDay && number % kDays == i && timeUs <= kDayUs &&
        (day.number == 0 || day.number == number)) {
      day.number = number;
      day.timeUs = std::min(kDayUs, day.timeUs + timeUs);
    }
  }
  const auto recent = stats.streak_;
  const auto last = core::LoadLe16(slot_, kAtLast);
  const auto length = core::LoadLe16(slot_, kAtLength);
  const auto longest = core::LoadLe16(slot_, kAtLongest);
  if (last <= kLastDay && length != 0 && length <= last && length <= longest && longest <= kLastDay) {
    stats.streak_ = {.last = last, .length = length, .longest = std::max(longest, recent.longest)};
    if (recent.last == 0) {
      // Keep the complete run until the next credit. A clock change may
      // temporarily hide its tail, and other slots may still be in the future.
      return true;
    }
  }
  // Also seeds the streak from existing cards with only the seven days.
  stats.UpdateStreak(recent.last != 0 ? recent.last : stats.DayAt(stats.anchorUs_, 0).number);
  if (recent.last == stats.streak_.last) {
    stats.streak_.length = std::max(stats.streak_.length, recent.length);
  }
  return true;
}

bool ReadingStats::DailyFile::Save(ReadingStats& stats) noexcept {
  if (!stats.daysChanged_ && !stats.goalChanged_) {
    return true;
  }
  if (!Load(stats)) {
    return false;
  }
  const auto made = core::MakeDirectories(storage_, kStatsFolder);
  if (made != core::StorageStatus::kOk && made != core::StorageStatus::kExists) {
    return false;
  }
  slot_.fill(0);
  core::StoreLe32(slot_, kAtGeneration, stats.generation_);
  slot_[kAtGoal] = stats.goalMinutes_;
  core::StoreLe16(slot_, kAtLast, stats.streak_.last);
  core::StoreLe16(slot_, kAtLength, stats.streak_.length);
  core::StoreLe16(slot_, kAtLongest, stats.streak_.longest);
  for (std::size_t i = 0; i < kDays; ++i) {
    const auto at = kAtDays + i * kDayBytes;
    const auto& day = stats.days_[i];
    core::StoreLe16(slot_, at, day.number);
    core::StoreLe64(slot_, at + 2, day.timeUs);
  }
  if (file_.Write(DailyPath(), slot_) != core::SlotStatus::kOk) {
    return false;
  }
  stats.daysChanged_ = false;
  stats.goalChanged_ = false;
  return true;
}

bool ReadingStats::File::Load(ReadingStats& stats, std::string_view name) noexcept {
  auto& book = stats.books_.front();
  if (book.loaded) {
    return true;
  }
  const auto status = file_.Read(StatsPath(name), slot_);
  if (status == core::SlotStatus::kStoreFailed) {
    return false;
  }
  book.loaded = true;
  if (status == core::SlotStatus::kNone || core::LoadLe32(slot_, kAtGeneration) != stats.generation_ ||
      core::LoadLe32(slot_, kAtBytes) != book.bytes || core::LoadLe32(slot_, kAtDirectory) != book.directory) {
    return true;
  }

  // A failed read at open can leave a few visits in memory by the time
  // the card works again. Add the old totals exactly once, only to the book.
  const Totals saved{.timeUs = core::LoadLe64(slot_, kAtTime),
                     .pages = core::LoadLe64(slot_, kAtPages),
                     .characters = core::LoadLe64(slot_, kAtCharacters),
                     .paceTimeUs = core::LoadLe64(slot_, kAtPaceTime),
                     .paceCharacters = core::LoadLe64(slot_, kAtPaceCharacters)};
  // An empty reset record can still remember a lifetime finish.
  if ((saved.pages == 0 ? saved.timeUs != 0 || saved.characters != 0
                        : saved.timeUs / saved.pages < kMinimumUs || saved.timeUs / saved.pages > kMaximumUs) ||
      saved.paceTimeUs > saved.timeUs || saved.paceCharacters > saved.characters ||
      (saved.paceTimeUs == 0) != (saved.paceCharacters == 0)) {
    return true;
  }
  if (slot_[kAtFinished] == 1) {
    if (book.finished) {
      // A failed read hid the previous finish until this retry.
      --stats.lifetime_.finished;
    }
    book.finished = true;
    book.savedFinished = true;
  }
  book.totals.timeUs += saved.timeUs;
  book.totals.pages += saved.pages;
  book.totals.characters += saved.characters;
  book.totals.paceTimeUs += saved.paceTimeUs;
  book.totals.paceCharacters += saved.paceCharacters;
  book.savedUs = saved.timeUs;
  book.savedPaceUs = saved.paceTimeUs;
  book.attemptedUs += saved.timeUs;
  return true;
}

bool ReadingStats::File::Save(ReadingStats& stats, std::string_view name, bool force, std::uint64_t now) noexcept {
  if (!stats.open_) {
    return true;
  }
  auto& book = stats.books_.front();
  // The library can return to the same visit. Save a snapshot without
  // adding the paused page to the running totals a second time.
  Totals totals = force ? stats.Read(now).book : book.totals;
  if (totals.timeUs == book.savedUs && totals.paceTimeUs == book.savedPaceUs && book.finished == book.savedFinished) {
    return true;
  }
  book.attemptedUs = totals.timeUs;
  if (!book.loaded) {
    // Never replace a record that the card failed to read.
    if (!Load(stats, name)) {
      return false;
    }
    totals = force ? stats.Read(now).book : book.totals;
  }
  return Write(stats, name, totals);
}

bool ReadingStats::File::Reset(ReadingStats& stats, std::string_view name) noexcept {
  if (!stats.open_ || !Load(stats, name) || !Write(stats, name, {})) {
    return false;
  }
  auto& book = stats.books_.front();
  book.totals = {};
  book.attemptedUs = 0;
  if (stats.visit_) {
    stats.visit_->bookStartUs = std::min(stats.visit_->elapsedUs, kMaximumUs);
  }
  return true;
}

bool ReadingStats::File::Write(ReadingStats& stats, std::string_view name, const Totals& totals) noexcept {
  auto& book = stats.books_.front();
  const auto made = core::MakeDirectories(storage_, kStatsFolder);
  if (made != core::StorageStatus::kOk && made != core::StorageStatus::kExists) {
    return false;
  }
  slot_.fill(0);
  core::StoreLe32(slot_, kAtGeneration, stats.generation_);
  slot_[kAtFinished] = book.finished ? 1 : 0;
  core::StoreLe32(slot_, kAtBytes, book.bytes);
  core::StoreLe32(slot_, kAtDirectory, book.directory);
  core::StoreLe64(slot_, kAtTime, totals.timeUs);
  core::StoreLe64(slot_, kAtPages, totals.pages);
  core::StoreLe64(slot_, kAtCharacters, totals.characters);
  core::StoreLe64(slot_, kAtPaceTime, totals.paceTimeUs);
  core::StoreLe64(slot_, kAtPaceCharacters, totals.paceCharacters);
  if (file_.Write(StatsPath(name), slot_) != core::SlotStatus::kOk) {
    return false;
  }
  book.savedFinished = book.finished;
  book.savedUs = totals.timeUs;
  book.savedPaceUs = totals.paceTimeUs;
  return true;
}

}  // namespace bn::reader
