#include "books/stats_store.h"

#include <algorithm>
#include <array>
#include <string>

#include "books/card_paths.h"
#include "books/reading_calendar.h"
#include "books/reading_stats.h"
#include "core/endian.h"

namespace bn::reader {

namespace {

// The offsets in a book's file (docs/reading-stats.md, Files on the card).
constexpr std::size_t kAtFinished = 6;
constexpr std::size_t kAtBytes = 12;
constexpr std::size_t kAtDirectory = 16;
constexpr std::size_t kAtTime = 20;
constexpr std::size_t kAtPages = 28;
constexpr std::size_t kAtCharacters = 36;
constexpr std::size_t kAtPaceTime = 44;
constexpr std::size_t kAtPaceCharacters = 52;
constexpr std::size_t kAtRecentTime = 60;
constexpr std::size_t kAtRecentCharacters = 64;

std::string StatsPath(std::string_view name) {
  std::string path(kStatsFolder);
  path += '/';
  path += BundleName(BookPath(name));
  return path;
}

// The offsets in the daily file.
constexpr std::size_t kAtGoal = 6;
constexpr std::size_t kAtHistoryLength = 7;
// The last seven days, for older firmware that shares the card.
constexpr std::size_t kAtWeek = 12;
constexpr std::size_t kDayBytes = 10;
constexpr std::size_t kAtLast = kAtWeek + ReadingCalendar::kWeekDays * kDayBytes;
constexpr std::size_t kAtLength = kAtLast + 2;
constexpr std::size_t kAtLongest = kAtLength + 2;
// The same in all three files. Files from older firmware have generation 0.
constexpr std::size_t kAtGeneration = 88;
constexpr std::size_t kAtHistory = kAtGeneration + 4;
static_assert(kAtHistory + ReadingCalendar::kDays * kDayBytes <= core::kSlotAtChecksum);
static_assert(kAtRecentCharacters + 8 <= kAtGeneration);
static_assert(kAtLongest + 2 <= kAtGeneration && kAtGeneration + 4 <= core::kSlotAtChecksum);

// The offsets in the lifetime file.
constexpr std::size_t kLifetimeTime = 12;
constexpr std::size_t kLifetimePages = 20;
constexpr std::size_t kLifetimeFinished = 28;

constexpr core::SlotKind kDailyKind{.magic = {'B', 'N', 'R', 'D'}, .version = 1};
constexpr core::SlotKind kLifetimeKind{.magic = {'B', 'N', 'R', 'L'}, .version = 1};
constexpr core::SlotKind kBookKind{.magic = {'B', 'N', 'R', 'S'}, .version = 1};
// The book that a lifetime record counted as finished, also in the lifetime
// file.
constexpr std::size_t kFinishBytes = 36;
constexpr std::size_t kFinishDirectory = 40;
constexpr std::size_t kFinishLength = 44;
constexpr std::size_t kFinishName = 92;
static_assert(kFinishName + UINT8_MAX <= core::kSlotAtChecksum);

std::string LifetimePath() { return std::string(kStatsFolder) + "/lifetime"; }
std::string DailyPath() { return std::string(kStatsFolder) + "/daily"; }

}  // namespace

void StatsStore::BeginRecord(std::uint32_t generation) noexcept {
  slot_.fill(0);
  core::StoreLe32(slot_, kAtGeneration, generation);
}

bool StatsStore::Commit(const core::SlotKind& kind, std::string_view path) noexcept {
  const auto made = core::MakeDirectories(storage_, kStatsFolder);
  if (made != core::StorageStatus::kOk && made != core::StorageStatus::kExists) {
    return false;
  }
  return file_.emplace(storage_, kind).Write(path, slot_) == core::SlotStatus::kOk;
}

bool StatsStore::Load(ReadingStats& stats, std::string_view name) noexcept {
  if (!LoadLifetime(stats)) {
    return false;  // Only the lifetime file has the current generation.
  }
  const bool book = !stats.open_ || LoadBook(stats, name);
  const bool daily = LoadDaily(stats);
  return book && daily;
}

bool StatsStore::Save(ReadingStats& stats, std::string_view name, bool force, std::uint64_t now) noexcept {
  const bool due = force || stats.CheckpointDue();
  if (!due && !stats.GoalChanged()) {
    return true;
  }
  if (!LoadLifetime(stats)) {
    return false;
  }
  // LoadBook() must come before SaveLifetime(), because the book's flag decides
  // whether the lifetime file counts the book. The daily file does not depend
  // on either, so this saves it even if they fail.
  const bool saved = !due || ((!stats.open_ || LoadBook(stats, name)) && SaveLifetime(stats, name, force, now) &&
                              SaveBook(stats, name, force, now));
  const bool daily = !stats.HasCalendar() || SaveDaily(stats);
  return saved && daily;
}

bool StatsStore::Reset(ReadingStats& stats, std::string_view name, ReadingStats::Scope scope,
                       std::uint64_t now) noexcept {
  if (!LoadLifetime(stats)) {
    return false;
  }
  if (scope == ReadingStats::Scope::kBook) {
    return stats.open_ && LoadBook(stats, name) && SaveLifetime(stats, name, true, now) && ResetBook(stats, name);
  }
  return (!stats.GoalChanged() || SaveDaily(stats)) && ResetLifetime(stats);
}

bool StatsStore::LoadLifetime(ReadingStats& stats) noexcept {
  if (stats.lifetimeLoaded_ && !stats.repairFinish_) {
    return true;
  }
  const auto status = file_.emplace(storage_, kLifetimeKind).Read(LifetimePath(), slot_);
  if (status == core::SlotStatus::kStoreFailed || (stats.repairFinish_ && status != core::SlotStatus::kOk)) {
    return false;
  }
  if (status == core::SlotStatus::kOk) {
    const auto generation = core::LoadLe32(slot_, kAtGeneration);
    const ReadingStats::Lifetime totals{.timeUs = core::LoadLe64(slot_, kLifetimeTime),
                                        .pages = core::LoadLe64(slot_, kLifetimePages),
                                        .finished = core::LoadLe64(slot_, kLifetimeFinished)};
    if (!RepairFinish(generation)) {
      return false;
    }
    // If the totals are already loaded, this call only repairs the flag. The
    // session already includes what the last save added to the file.
    if (!stats.lifetimeLoaded_) {
      stats.generation_ = generation;
      stats.lifetime_ = totals;
      stats.savedLifetimeUs_ = totals.timeUs;
    }
  }
  stats.lifetimeLoaded_ = true;
  stats.repairFinish_ = false;
  return true;
}

// Sets the finished flag in the file of the book that the lifetime record in
// slot_ counted, if the flag is missing. This must happen before the next write
// of the lifetime file, which may omit that book.
bool StatsStore::RepairFinish(std::uint32_t generation) noexcept {
  const auto length = slot_[kFinishLength];
  if (length == 0) {
    return true;
  }
  const std::string name(slot_.begin() + kFinishName, slot_.begin() + kFinishName + length);
  if (!IsBookName(name) || name.find_first_of("/\\") != std::string::npos || name.contains('\0')) {
    return false;
  }
  const auto path = StatsPath(name);
  const auto bytes = core::LoadLe32(slot_, kFinishBytes);
  const auto directory = core::LoadLe32(slot_, kFinishDirectory);
  auto& book = file_.emplace(storage_, kBookKind);
  const auto status = book.Read(path, slot_);
  if (status == core::SlotStatus::kStoreFailed) {
    return false;
  }
  if (status == core::SlotStatus::kOk && core::LoadLe32(slot_, kAtGeneration) == generation &&
      core::LoadLe32(slot_, kAtBytes) == bytes && core::LoadLe32(slot_, kAtDirectory) == directory) {
    if (slot_[kAtFinished] == 1) {
      return true;
    }
  } else {
    BeginRecord(generation);
    core::StoreLe32(slot_, kAtBytes, bytes);
    core::StoreLe32(slot_, kAtDirectory, directory);
  }
  slot_[kAtFinished] = 1;
  return book.Write(path, slot_) == core::SlotStatus::kOk;
}

bool StatsStore::SaveLifetime(ReadingStats& stats, std::string_view name, bool force, std::uint64_t now) noexcept {
  auto& book = stats.books_.front();
  const bool finish = stats.open_ && book.finish == ReadingStats::Finish::kPending;
  auto totals = force ? stats.Read(now).lifetime : stats.AllBooks(stats.session_);
  if (!finish && totals.timeUs == stats.savedLifetimeUs_) {
    return true;
  }
  // Set this before the write, so that after a failure the next attempt waits
  // for the next checkpoint.
  book.attemptedUs = book.totals.timeUs;
  // Another book in memory may also be kPending. This record can name only one
  // book, so it counts only the open book.
  totals.finished = stats.lifetime_.finished + (finish ? 1 : 0);
  if (!WriteLifetime(totals, stats.generation_, finish ? name : std::string_view{}, book.bytes, book.directory)) {
    return false;
  }
  if (finish) {
    book.finish = ReadingStats::Finish::kCounted;
    stats.repairFinish_ = true;
    stats.lifetime_.finished = totals.finished;
  }
  stats.savedLifetimeUs_ = totals.timeUs;
  return true;
}

bool StatsStore::ResetLifetime(ReadingStats& stats) noexcept {
  // This write is the reset: the records of all books and the days have an
  // older generation from here on. Clear the figures in memory only if it
  // succeeds.
  if (stats.generation_ == UINT32_MAX || !WriteLifetime({}, stats.generation_ + 1)) {
    return false;
  }
  ++stats.generation_;
  stats.ClearHistory();
  // Write the other slot too. Otherwise, damage to the first would bring the
  // old record back.
  return WriteLifetime({}, stats.generation_);
}

bool StatsStore::WriteLifetime(const ReadingStats::Lifetime& totals, std::uint32_t generation, std::string_view finish,
                               std::uint32_t bytes, std::uint32_t directory) noexcept {
  if (finish.size() > UINT8_MAX) {
    return false;
  }
  BeginRecord(generation);
  core::StoreLe64(slot_, kLifetimeTime, totals.timeUs);
  core::StoreLe64(slot_, kLifetimePages, totals.pages);
  core::StoreLe64(slot_, kLifetimeFinished, totals.finished);
  if (!finish.empty()) {
    core::StoreLe32(slot_, kFinishBytes, bytes);
    core::StoreLe32(slot_, kFinishDirectory, directory);
    slot_[kFinishLength] = static_cast<std::uint8_t>(finish.size());
    std::ranges::copy(finish, slot_.begin() + kFinishName);
  }
  return Commit(kLifetimeKind, LifetimePath());
}

bool StatsStore::LoadDaily(ReadingStats& stats) noexcept {
  auto& calendar = stats.calendar_;
  if (calendar.daysLoaded_ || !stats.HasCalendar()) {
    return true;
  }
  const auto status = file_.emplace(storage_, kDailyKind).Read(DailyPath(), slot_);
  if (status == core::SlotStatus::kStoreFailed) {
    return false;
  }
  calendar.daysLoaded_ = true;
  if (status == core::SlotStatus::kNone) {
    return true;
  }
  const auto goal = slot_[kAtGoal];
  if (!calendar.goalChanged_ && std::ranges::find(ReadingCalendar::kGoals, goal) != ReadingCalendar::kGoals.end()) {
    calendar.goalMinutes_ = goal;
  }
  // Clearing all history does not change the goal.
  if (core::LoadLe32(slot_, kAtGeneration) != stats.generation_) {
    return true;
  }
  // A record has the 30 days, or only the seven if older firmware wrote it.
  const bool extended = slot_[kAtHistoryLength] == ReadingCalendar::kDays;
  const auto count = extended ? ReadingCalendar::kDays : ReadingCalendar::kWeekDays;
  const auto base = extended ? kAtHistory : kAtWeek;
  std::array<bool, ReadingCalendar::kDays> fromCard{};
  for (std::size_t i = 0; i < count; ++i) {
    const auto at = base + i * kDayBytes;
    const auto number = core::LoadLe16(slot_, at);
    const auto timeUs = core::LoadLe64(slot_, at + 2);
    if (number == 0 || number > ReadingCalendar::kLastDay || number % count != i || timeUs > ReadingCalendar::kDayUs) {
      continue;
    }
    // Adds the reading since startup, if an earlier read failed. Two of the
    // seven days can have the same index here. This keeps the later day.
    const auto index = number % ReadingCalendar::kDays;
    auto& day = calendar.days_[index];
    if (day.number == number) {
      day.timeUs = std::min(ReadingCalendar::kDayUs, day.timeUs + timeUs);
    } else if (day.number == 0 || (fromCard[index] && number > day.number)) {
      day = {.timeUs = timeUs, .number = number};
      fromCard[index] = true;
    }
  }
  calendar.RestoreStreak(core::LoadLe16(slot_, kAtLast), core::LoadLe16(slot_, kAtLength),
                         core::LoadLe16(slot_, kAtLongest));
  return true;
}

// Writes the goal immediately. Without an open book, the library has no later
// save that would write it.
bool StatsStore::SetGoal(ReadingStats& stats, std::uint8_t minutes) noexcept {
  if (!stats.HasCalendar() || std::ranges::find(ReadingCalendar::kGoals, minutes) == ReadingCalendar::kGoals.end() ||
      !LoadLifetime(stats) || !LoadDaily(stats)) {
    return false;
  }
  return (minutes == stats.calendar_.goalMinutes_ && !stats.GoalChanged()) || WriteDaily(stats, minutes);
}

bool StatsStore::SaveDaily(ReadingStats& stats) noexcept {
  const auto& calendar = stats.calendar_;
  if (!calendar.daysChanged_ && !calendar.goalChanged_) {
    return true;
  }
  if (!LoadDaily(stats)) {
    return false;
  }
  return WriteDaily(stats, calendar.goalMinutes_);
}

bool StatsStore::WriteDaily(ReadingStats& stats, std::uint8_t goal) noexcept {
  auto& calendar = stats.calendar_;
  BeginRecord(stats.generation_);
  slot_[kAtGoal] = goal;
  core::StoreLe16(slot_, kAtLast, calendar.streak_.last);
  core::StoreLe16(slot_, kAtLength, calendar.streak_.length);
  core::StoreLe16(slot_, kAtLongest, calendar.streak_.longest);
  slot_[kAtHistoryLength] = ReadingCalendar::kDays;
  for (const auto& day : calendar.days_) {
    if (day.number == 0 || day.timeUs == 0) {
      continue;
    }
    const auto at = kAtHistory + day.number % ReadingCalendar::kDays * kDayBytes;
    core::StoreLe16(slot_, at, day.number);
    core::StoreLe64(slot_, at + 2, day.timeUs);
    const auto week = kAtWeek + day.number % ReadingCalendar::kWeekDays * kDayBytes;
    if (day.number > core::LoadLe16(slot_, week)) {
      core::StoreLe16(slot_, week, day.number);
      core::StoreLe64(slot_, week + 2, day.timeUs);
    }
  }
  if (!Commit(kDailyKind, DailyPath())) {
    return false;
  }
  calendar.goalMinutes_ = goal;
  calendar.daysChanged_ = false;
  calendar.goalChanged_ = false;
  return true;
}

bool StatsStore::LoadBook(ReadingStats& stats, std::string_view name) noexcept {
  auto& book = stats.books_.front();
  if (book.loaded) {
    return true;
  }
  const auto status = file_.emplace(storage_, kBookKind).Read(StatsPath(name), slot_);
  if (status == core::SlotStatus::kStoreFailed) {
    return false;
  }
  book.loaded = true;
  if (status == core::SlotStatus::kNone || core::LoadLe32(slot_, kAtGeneration) != stats.generation_ ||
      core::LoadLe32(slot_, kAtBytes) != book.bytes || core::LoadLe32(slot_, kAtDirectory) != book.directory) {
    return true;
  }

  // The book can already have visits, if an earlier read failed. This adds the
  // totals from the card to them once. The lifetime totals already include the
  // totals from the card.
  const ReadingStats::Totals saved{.timeUs = core::LoadLe64(slot_, kAtTime),
                                   .pages = core::LoadLe64(slot_, kAtPages),
                                   .characters = core::LoadLe64(slot_, kAtCharacters),
                                   .paceTimeUs = core::LoadLe64(slot_, kAtPaceTime),
                                   .paceCharacters = core::LoadLe64(slot_, kAtPaceCharacters)};
  // Ignores a record with impossible totals. A record without pages is valid: a
  // reset writes one, and it can have the finished flag.
  if ((saved.pages == 0 ? saved.timeUs != 0 || saved.characters != 0
                        : saved.timeUs / saved.pages < ReadingStats::kMinimumUs ||
                              saved.timeUs / saved.pages > ReadingStats::kMaximumUs) ||
      saved.paceTimeUs > saved.timeUs || saved.paceCharacters > saved.characters ||
      (saved.paceTimeUs == 0) != (saved.paceCharacters == 0)) {
    return true;
  }
  if (slot_[kAtFinished] == 1) {
    book.finish = ReadingStats::Finish::kSaved;
  }
  book.totals.timeUs += saved.timeUs;
  book.totals.pages += saved.pages;
  book.totals.characters += saved.characters;
  book.totals.paceTimeUs += saved.paceTimeUs;
  book.totals.paceCharacters += saved.paceCharacters;
  book.savedUs = saved.timeUs;
  book.RestorePace(saved, core::LoadLe32(slot_, kAtRecentTime), core::LoadLe64(slot_, kAtRecentCharacters));
  book.attemptedUs += saved.timeUs;
  return true;
}

bool StatsStore::SaveBook(ReadingStats& stats, std::string_view name, bool force, std::uint64_t now) noexcept {
  if (!stats.open_) {
    return true;
  }
  auto& book = stats.books_.front();
  // A forced save includes the visit that is still open, but must not add it to
  // the totals in memory: the visit may continue after the library closes.
  const ReadingStats::Totals totals = force ? stats.Read(now).book : book.totals;
  if (totals.timeUs == book.savedUs && book.unsavedSamples == 0 && book.finish != ReadingStats::Finish::kCounted) {
    return true;
  }
  book.attemptedUs = totals.timeUs;
  return WriteBook(stats, name, totals);
}

bool StatsStore::ResetBook(ReadingStats& stats, std::string_view name) noexcept {
  if (!stats.open_ || !WriteBook(stats, name, {})) {
    return false;
  }
  stats.ClearBook();
  return true;
}

bool StatsStore::WriteBook(ReadingStats& stats, std::string_view name, const ReadingStats::Totals& totals) noexcept {
  auto& book = stats.books_.front();
  BeginRecord(stats.generation_);
  slot_[kAtFinished] = book.finish == ReadingStats::Finish::kNone ? 0 : 1;
  core::StoreLe32(slot_, kAtBytes, book.bytes);
  core::StoreLe32(slot_, kAtDirectory, book.directory);
  core::StoreLe64(slot_, kAtTime, totals.timeUs);
  core::StoreLe64(slot_, kAtPages, totals.pages);
  core::StoreLe64(slot_, kAtCharacters, totals.characters);
  core::StoreLe64(slot_, kAtPaceTime, totals.paceTimeUs);
  core::StoreLe64(slot_, kAtPaceCharacters, totals.paceCharacters);
  if (totals.paceTimeUs != 0) {
    core::StoreLe32(slot_, kAtRecentTime, book.recentTimeUs);
    core::StoreLe64(slot_, kAtRecentCharacters, book.recentCharacters);
  }
  if (!Commit(kBookKind, StatsPath(name))) {
    return false;
  }
  if (book.finish == ReadingStats::Finish::kCounted) {
    book.finish = ReadingStats::Finish::kSaved;
  }
  stats.repairFinish_ = false;
  book.savedUs = totals.timeUs;
  book.unsavedSamples = 0;
  return true;
}

}  // namespace bn::reader
