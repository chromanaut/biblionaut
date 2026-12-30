#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

#include "books/reading_calendar.h"
#include "core/date_time.h"
#include "epub/bundle.h"

namespace bn::reader {

// Session, book, lifetime and daily activity. The viewer supplies times only at page
// transitions and on request. See docs/reading-stats.md.
class ReadingStats final {
 public:
  static constexpr std::uint64_t kMinimumUs = 2'000'000;
  static constexpr std::uint64_t kMaximumUs = 120'000'000;
  static constexpr std::size_t kRecentBooks = 4;
  static constexpr std::uint64_t kCheckpointUs = 180'000'000;

  enum class Scope : std::uint8_t { kBook, kAll };
  using Day = ReadingCalendar::Day;
  using Week = ReadingCalendar::Week;

  void StartCalendar(const core::DateTime& local, std::uint64_t now) noexcept { calendar_.Start(local, now); }
  bool HasCalendar() const noexcept { return calendar_.Started(); }
  bool GoalChanged() const noexcept { return calendar_.GoalChanged(); }
  void ChooseGoal(std::uint8_t minutes) noexcept { calendar_.ChooseGoal(minutes); }
  Day DayAt(std::uint64_t now, std::size_t daysAgo) const noexcept;
  Week LastWeek(std::uint64_t now) const noexcept;

  struct Totals {
    std::uint64_t timeUs = 0;
    std::uint64_t pages = 0;
    std::uint64_t characters = 0;
    // Only pages followed by a single forward turn contribute to pace.
    std::uint64_t paceTimeUs = 0;
    std::uint64_t paceCharacters = 0;
  };
  struct Lifetime {
    std::uint64_t timeUs = 0;
    std::uint64_t pages = 0;
    std::uint64_t finished = 0;
  };
  struct Snapshot {
    Totals session;
    Totals book;
    Lifetime lifetime{};
    // Recent pace for speed and time left. Older records have only totals.
    std::uint32_t recentUsPerCharacter = 0;
    std::uint64_t PaceUsPerCharacter() const noexcept;
  };

  void OpenBook(std::string_view name, const epub::BundleBook& book) noexcept;
  bool CheckpointDue() const noexcept;
  void CloseBook(std::uint64_t now) noexcept;
  // Pause at the press. A canceled request or a redraw resumes the
  // same visit to the page, with the same time limit.
  void Pause(std::uint64_t now) noexcept;
  void Resume(std::uint64_t now) noexcept;
  // The reader went forward from the page of the current visit and found the end
  // of the book. Counts the book as finished if that is its last page, however
  // short the visit was.
  void PassEnd() noexcept;
  void BeginPage(std::uint64_t now, std::uint32_t characters, bool last = false) noexcept;
  void EndPage(std::uint64_t now, bool forward = false) noexcept;
  // Include the current visit without committing it or guessing the next turn.
  Snapshot Read(std::uint64_t now) const noexcept;

 private:
  friend class StatsStore;
  // A qualifying visit becomes a lifetime count before the flag reaches
  // the book file. Only the pending state adds to the displayed count.
  enum class Finish : std::uint8_t { kNone, kPending, kCounted, kSaved };
  void ClearHistory() noexcept;
  void ClearBook() noexcept;
  struct Book {
    std::uint64_t name = 0;
    std::uint32_t bytes = 0;
    std::uint32_t directory = 0;
    Totals totals;
    std::uint64_t savedUs = 0;
    std::uint64_t attemptedUs = 0;
    // Keep fractional characters so short pages survive repeated discounting.
    std::uint64_t recentCharacters = 0;
    std::uint32_t recentTimeUs = 0;
    std::uint8_t unsavedSamples = 0;
    bool loaded = false;
    Finish finish = Finish::kNone;

    void Sample(std::uint64_t timeUs, std::uint32_t characters) noexcept;
    void RestorePace(const Totals& saved, std::uint32_t timeUs, std::uint64_t characters) noexcept;
    std::uint32_t RecentPace() const noexcept;
  };
  struct Visit {
    bool last = false;
    std::uint32_t characters = 0;
    std::uint64_t elapsedUs = 0;
    // Resetting this book leaves the session and the page limit intact.
    std::uint64_t bookStartUs = 0;
    std::optional<std::uint64_t> since;

    std::uint64_t Elapsed(std::uint64_t now) const noexcept;
    void AddTo(Totals& totals, std::uint64_t now, bool forward, std::uint64_t skipUs = 0) const noexcept;
  };

  ReadingCalendar::Interval ActiveInterval(std::uint64_t now) const noexcept;
  ReadingCalendar calendar_;

  Lifetime AllBooks(const Totals& session) const noexcept;
  // Saved time and pages predate this session. Uncommitted finishes live with their books.
  Lifetime lifetime_;
  std::uint64_t savedLifetimeUs_ = 0;
  std::uint32_t generation_ = 0;
  bool lifetimeLoaded_ = false;
  bool repairFinish_ = false;
  Totals session_;
  std::array<Book, kRecentBooks> books_{};
  bool open_ = false;
  std::optional<Visit> visit_;
};

}  // namespace bn::reader
