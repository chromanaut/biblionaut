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

// Measures reading time, pages, and characters for the session, each book, all
// books, and each day (docs/reading-stats.md).
//
// The viewer calls BeginPage() when the panel shows a page, Pause() at a press,
// and then Resume() for the same page or EndPage() for another. Every `now` is
// a time of the monotonic clock in microseconds. The object needs no calls
// while the reader reads. StatsStore reads and writes the totals on the card.
class ReadingStats final {
 public:
  // A shorter visit to a page does not count.
  static constexpr std::uint64_t kMinimumUs = 2'000'000;
  // The most time that a visit earns.
  static constexpr std::uint64_t kMaximumUs = 120'000'000;
  // The most books that the object keeps in memory.
  static constexpr std::size_t kRecentBooks = 4;
  // The credited time in a book after which a save is due (CheckpointDue()).
  static constexpr std::uint64_t kCheckpointUs = 180'000'000;

  // The statistics that a reset clears.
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
    // The part from the visits that count for the speed.
    std::uint64_t paceTimeUs = 0;
    std::uint64_t paceCharacters = 0;
  };
  struct Lifetime {
    std::uint64_t timeUs = 0;
    std::uint64_t pages = 0;
    std::uint64_t finished = 0;  // How many books the reader has finished.
  };
  struct Snapshot {
    Totals session;
    Totals book;
    Lifetime lifetime{};
    std::uint32_t recentUsPerCharacter = 0;  // The recent pace, or 0 if the book has none.
    // Returns the recent pace, or else the book's average. Returns 0 if no
    // visit has counted for the speed.
    std::uint64_t PaceUsPerCharacter() const noexcept;
  };

  // `name` is the name of the EPUB in the folder of books. Call CloseBook() for
  // the previous book first.
  void OpenBook(std::string_view name, const epub::BundleBook& book) noexcept;
  // Returns whether the open book has gained kCheckpointUs since the last
  // attempt to save it.
  bool CheckpointDue() const noexcept;
  void CloseBook(std::uint64_t now) noexcept;
  // Pauses the visit at a press. Resume() continues the same visit, if the
  // viewer cancels the request or shows the same page again.
  void Pause(std::uint64_t now) noexcept;
  void Resume(std::uint64_t now) noexcept;
  // Counts the book as finished if the current visit is to its last page, even
  // if the visit was short. Call this when the reader turns forward to the end
  // of the book.
  void PassEnd() noexcept;
  // `last` is whether the page is the last of the book.
  void BeginPage(std::uint64_t now, std::uint32_t characters, bool last = false) noexcept;
  // `forward` is whether the reader turned one page forward. Only then can the
  // visit count for the speed.
  void EndPage(std::uint64_t now, bool forward = false) noexcept;
  // Returns the totals with the current visit, and changes nothing. The current
  // visit does not count for the speed yet.
  Snapshot Read(std::uint64_t now) const noexcept;

 private:
  friend class StatsStore;
  // Whether the reader has finished a book, and how much of that is on the
  // card.
  enum class Finish : std::uint8_t {
    kNone,
    kPending,  // Finished, but lifetime_.finished does not include the book.
    kCounted,  // The lifetime file counts the book, but the book's file has no flag.
    kSaved,    // Both files include the book.
  };
  void ClearHistory() noexcept;
  void ClearBook() noexcept;
  struct Book {
    std::uint64_t name = 0;       // The hash of the EPUB's name.
    std::uint32_t bytes = 0;      // The size of the EPUB.
    std::uint32_t directory = 0;  // The checksum of its ZIP directory.
    Totals totals;
    std::uint64_t savedUs = 0;      // The time in the book's file.
    std::uint64_t attemptedUs = 0;  // The time at the last attempt to save.
    // The weighted sums of the recent pace. The characters are in units of
    // 1/65,536, so that the weight of a short page does not round to 0.
    std::uint64_t recentCharacters = 0;
    std::uint32_t recentTimeUs = 0;
    std::uint8_t unsavedSamples = 0;  // How many visits changed the sums since the last save.
    bool loaded = false;              // Whether the totals include those on the card.
    Finish finish = Finish::kNone;

    // Adds a visit to the recent pace.
    void Sample(std::uint64_t timeUs, std::uint32_t characters) noexcept;
    // Adds the sums from the book's file. Uses the average of `saved` if they
    // are missing or invalid.
    void RestorePace(const Totals& saved, std::uint32_t timeUs, std::uint64_t characters) noexcept;
    std::uint32_t RecentPace() const noexcept;
  };
  struct Visit {
    bool last = false;  // Whether the page is the last of the book.
    std::uint32_t characters = 0;
    std::uint64_t elapsedUs = 0;  // The time before the last pause.
    // The part of the visit before the reader reset the book. It counts for the
    // session, but not for the book.
    std::uint64_t bookStartUs = 0;
    std::optional<std::uint64_t> since;  // When the visit began or continued, or nothing while it is paused.

    std::uint64_t Elapsed(std::uint64_t now) const noexcept;
    // Adds the visit to `totals`, except for its first `skipUs`.
    void AddTo(Totals& totals, std::uint64_t now, bool forward, std::uint64_t skipUs = 0) const noexcept;
  };

  // Returns the visible interval of the visit that has not ended yet.
  ReadingCalendar::Interval ActiveInterval(std::uint64_t now) const noexcept;
  ReadingCalendar calendar_;

  // Returns the lifetime totals with those of `session`.
  Lifetime AllBooks(const Totals& session) const noexcept;
  // The time and the pages before this session, and the finished books that the
  // lifetime file counts. A book that it does not count yet is kPending.
  Lifetime lifetime_;
  std::uint64_t savedLifetimeUs_ = 0;  // The time in the lifetime file.
  std::uint32_t generation_ = 0;       // The card's generation, which changes when the reader clears all history.
  bool lifetimeLoaded_ = false;
  bool repairFinish_ = false;  // Whether a book's file may lack the flag for a book that the lifetime file counts.
  Totals session_;
  std::array<Book, kRecentBooks> books_{};  // The open book, or the last one, is first.
  bool open_ = false;
  std::optional<Visit> visit_;
};

}  // namespace bn::reader
