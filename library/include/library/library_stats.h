#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "books/reading_stats.h"
#include "ui/menu.h"

namespace bn::reader {

class BookShelf;

// The rows of the Stats tab: the reading statistics of all books, the daily
// goal, and the action that clears the history (docs/screens.md, Library
// statistics). SettingsMenu shows them.
//
// All rows use the time from the constructor, so that they belong to the same
// day even if the tab stays open past midnight. The book viewer is paused
// meanwhile, so it adds nothing to the statistics.
class LibraryStats final {
 public:
  // Shows that there is no history.
  LibraryStats() = default;
  // Returns rows that tell the reader that the card failed.
  static LibraryStats ReadFailed() noexcept {
    LibraryStats stats;
    stats.state_ = State::kReadFailed;
    return stats;
  }
  // `now` is the current time of core::Clock. `shelf` saves a goal and clears
  // the history. It is null in the desktop's preview, where both fail.
  // `reading` and `shelf` must outlast this object.
  LibraryStats(ReadingStats& reading, std::uint64_t now, BookShelf* shelf) noexcept;

  // The numbers of the lists.
  static constexpr std::uint16_t kStats = 1;
  static constexpr std::uint16_t kHistory = 2;
  static constexpr std::uint16_t kGoal = 3;
  static constexpr std::uint16_t kResetAll = 4;
  static constexpr bool Has(std::uint16_t list) noexcept { return list >= kStats && list <= kResetAll; }

  // Call this when the reader opens one of the lists. It clears the message
  // about a failed save.
  void Entered() noexcept { failed_ = false; }
  // Applies a choice, and saves it immediately. If the save fails, returns
  // kStay, and the list shows that.
  ui::MenuAfter Choose(std::uint16_t list, std::size_t index) noexcept;
  std::string Title(std::uint16_t list) const;

  std::size_t Count(std::uint16_t list) const noexcept;
  ui::MenuItem ItemAt(std::uint16_t list, std::size_t index) const noexcept;
  ui::MenuHeading HeadingAt(std::size_t index) const;
  ui::MenuText TextAt(std::uint16_t list, std::size_t index) const;

 private:
  // Returns the first row of the weekly summary, after the rows of the last
  // days.
  std::size_t SummaryStart() const noexcept;
  // Returns the row that opens kResetAll, the last one.
  std::size_t ResetRow() const noexcept;

  ReadingStats* reading_ = nullptr;
  BookShelf* shelf_ = nullptr;
  std::uint64_t now_ = 0;
  enum class State : std::uint8_t { kEmpty, kHistory, kReadFailed };
  State state_ = State::kEmpty;
  bool failed_ = false;   // Whether the last choice could not be saved.
  bool cleared_ = false;  // Whether the reader has cleared the history since the tab opened.
};

}  // namespace bn::reader
