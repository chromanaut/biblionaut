#include <algorithm>
#include <string>

#include "core/endian.h"
#include "reader/card_paths.h"
#include "reader/reading_stats.h"

namespace bn::reader {

namespace {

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
static_assert(kAtDays + ReadingStats::kDays * kDayBytes <= core::kSlotAtChecksum);

std::string DailyPath() { return std::string(kStatsFolder) + "/daily"; }

}  // namespace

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
  slot_[kAtGoal] = stats.goalMinutes_;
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
  if (status == core::SlotStatus::kNone || core::LoadLe32(slot_, kAtBytes) != book.bytes ||
      core::LoadLe32(slot_, kAtDirectory) != book.directory) {
    return true;
  }

  // A failed read at open can leave a few visits in memory by the time
  // the card works again. Add the old totals exactly once, only to the book.
  const Totals saved{.timeUs = core::LoadLe64(slot_, kAtTime),
                     .pages = core::LoadLe64(slot_, kAtPages),
                     .characters = core::LoadLe64(slot_, kAtCharacters),
                     .paceTimeUs = core::LoadLe64(slot_, kAtPaceTime),
                     .paceCharacters = core::LoadLe64(slot_, kAtPaceCharacters)};
  if (saved.pages == 0 || saved.timeUs / saved.pages < kMinimumUs || saved.timeUs / saved.pages > kMaximumUs ||
      saved.paceTimeUs > saved.timeUs || saved.paceCharacters > saved.characters ||
      (saved.paceTimeUs == 0) != (saved.paceCharacters == 0)) {
    return true;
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
  if (totals.timeUs == book.savedUs && totals.paceTimeUs == book.savedPaceUs) {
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
  const auto made = core::MakeDirectories(storage_, kStatsFolder);
  if (made != core::StorageStatus::kOk && made != core::StorageStatus::kExists) {
    return false;
  }
  slot_.fill(0);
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
  book.savedUs = totals.timeUs;
  book.savedPaceUs = totals.paceTimeUs;
  return true;
}

}  // namespace bn::reader
