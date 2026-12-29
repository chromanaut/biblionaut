#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

#include "core/date_time.h"
#include "core/slot_file.h"
#include "core/storage.h"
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
  struct Totals;

  // The shelf shares this space with the place file. Neither keeps an open
  // handle between calls.
  class File final {
   public:
    explicit File(core::Storage& storage) noexcept : storage_(storage) {}
    [[nodiscard]] bool Load(ReadingStats& stats, std::string_view name) noexcept;
    [[nodiscard]] bool Save(ReadingStats& stats, std::string_view name, bool force, std::uint64_t now) noexcept;
    [[nodiscard]] bool Reset(ReadingStats& stats, std::string_view name) noexcept;

   private:
    bool Write(ReadingStats& stats, std::string_view name, const Totals& totals) noexcept;
    core::Storage& storage_;
    core::SlotFile file_{storage_, {.magic = {'B', 'N', 'R', 'S'}, .version = 1}};
    std::array<std::uint8_t, core::kSlotBytes> slot_{};
  };

  // Days are numbered from 1 (1 January 2000). Zero means no local date.
  static constexpr std::size_t kDays = 7;
  static constexpr std::uint32_t kSecondsPerDay = 86'400;
  static constexpr std::array<std::uint8_t, 8> kGoals = {0, 5, 10, 15, 20, 30, 45, 60};
  struct Day {
    std::uint64_t timeUs = 0;
    std::uint16_t number = 0;
    std::uint8_t goalMinutes = 0;
  };

  struct Week {
    std::uint64_t timeUs = 0;
    std::uint16_t current = 0;
    std::uint16_t longest = 0;
    std::uint8_t days = 0;
  };
  Week LastWeek(std::uint64_t now) const noexcept;

  class DailyFile final {
   public:
    explicit DailyFile(core::Storage& storage) noexcept : storage_(storage) {}
    [[nodiscard]] bool Load(ReadingStats& stats) noexcept;
    [[nodiscard]] bool Save(ReadingStats& stats) noexcept;

   private:
    core::Storage& storage_;
    core::SlotFile file_{storage_, {.magic = {'B', 'N', 'R', 'D'}, .version = 1}};
    std::array<std::uint8_t, core::kSlotBytes> slot_{};
  };

  // Anchor local time on card startup and after a clock edit. Elapsed time stays monotonic.
  void StartCalendar(const core::DateTime& local, std::uint64_t now) noexcept;
  bool HasCalendar() const noexcept { return localUs_ != 0; }
  bool GoalChanged() const noexcept { return goalChanged_; }
  void ChooseGoal(std::uint8_t minutes) noexcept;
  Day DayAt(std::uint64_t now, std::size_t daysAgo) const noexcept;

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
  class LifetimeFile final {
   public:
    explicit LifetimeFile(core::Storage& storage) noexcept : storage_(storage) {}
    [[nodiscard]] bool Load(ReadingStats& stats) noexcept;
    [[nodiscard]] bool Save(ReadingStats& stats, std::string_view name, bool force, std::uint64_t now) noexcept;
    [[nodiscard]] bool Reset(ReadingStats& stats) noexcept;

   private:
    bool Write(const Lifetime& totals, std::uint32_t generation, std::string_view finish = {}, std::uint32_t bytes = 0,
               std::uint32_t directory = 0) noexcept;
    bool RepairFinish(std::uint32_t generation) noexcept;
    core::Storage& storage_;
    std::optional<core::SlotFile> file_;
    std::array<std::uint8_t, core::kSlotBytes> slot_{};
  };

  struct Snapshot {
    Totals session;
    Totals book;
    Lifetime lifetime{};
  };

  void OpenBook(std::string_view name, const epub::BundleBook& book) noexcept;
  bool CheckpointDue() const noexcept;
  void CloseBook(std::uint64_t now) noexcept;
  // Pause at the press. A canceled request or a redraw resumes the
  // same visit to the page, with the same time limit.
  void Pause(std::uint64_t now) noexcept;
  void Resume(std::uint64_t now) noexcept;
  void BeginPage(std::uint64_t now, std::uint32_t characters, bool last = false) noexcept;
  void EndPage(std::uint64_t now, bool forward = false) noexcept;
  // Include the current visit without committing it or guessing the next turn.
  Snapshot Read(std::uint64_t now) const noexcept;

 private:
  struct Book {
    std::uint64_t name = 0;
    std::uint32_t bytes = 0;
    std::uint32_t directory = 0;
    Totals totals;
    std::uint64_t savedUs = 0;
    std::uint64_t savedPaceUs = 0;
    std::uint64_t attemptedUs = 0;
    bool loaded = false;
    bool finished = false;
    bool counted = false;
    bool savedFinished = false;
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

  static constexpr std::uint64_t kDayUs = std::uint64_t{kSecondsPerDay} * 1'000'000;
  static constexpr std::uint16_t kLastDay = 36'525;
  struct Record {
    std::uint64_t timeUs = 0;
    // Pauses can split a visit before it qualifies for credit.
    std::uint32_t pendingUs = 0;
    std::uint16_t number = 0;
  };
  std::uint64_t LocalTime(std::uint64_t now) const noexcept;
  void AddInterval(std::uint64_t since, std::uint64_t elapsed, std::uint64_t previous) noexcept;
  // Credit pending time through the final date of the interval, or discard it at zero.
  void FinishIntervals(std::uint16_t through) noexcept;

  struct Streak {
    std::uint16_t last = 0;
    std::uint16_t length = 0;
    std::uint16_t longest = 0;
    Streak Through(std::uint16_t today) const noexcept;
    void Include(std::uint16_t number) noexcept;
  };
  void UpdateStreak(std::uint16_t through) noexcept;
  Streak streak_;
  std::array<Record, kDays> days_{};
  std::uint64_t localUs_ = 0;
  std::uint64_t anchorUs_ = 0;
  std::uint8_t goalMinutes_ = 0;
  bool goalChanged_ = false;
  bool daysLoaded_ = false;
  bool daysChanged_ = false;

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
