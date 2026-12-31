#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "reader/reading_stats.h"
#include "ui/menu.h"

namespace bn::reader {

class BookShelf;

// The viewer stays paused while the tab is open. Use one time for all
// rows, even when paging across midnight. The preview has no shelf.
class LibraryStats final {
 public:
  LibraryStats() = default;  // No history supplied.
  static LibraryStats ReadFailed() noexcept {
    LibraryStats stats;
    stats.state_ = State::kReadFailed;
    return stats;
  }
  LibraryStats(ReadingStats& reading, std::uint64_t now, BookShelf* shelf) noexcept;

  static constexpr std::uint16_t kStats = 1;
  static constexpr std::uint16_t kHistory = 2;
  static constexpr std::uint16_t kGoal = 3;
  static constexpr std::uint16_t kResetAll = 4;
  static constexpr const char* kHistoryTitle = "Last 30 days";
  static constexpr bool Has(std::uint16_t list) noexcept { return list >= kStats && list <= kResetAll; }

  void Entered() noexcept { failed_ = false; }
  ui::MenuAfter Choose(std::uint16_t list, std::size_t index) noexcept;
  std::string Title(std::uint16_t list) const;

  std::size_t Count(std::uint16_t list) const noexcept;
  ui::MenuItem ItemAt(std::uint16_t list, std::size_t index) const noexcept;
  ui::MenuHeading HeadingAt(std::size_t index) const;
  ui::MenuText TextAt(std::uint16_t list, std::size_t index) const;

 private:
  std::size_t SummaryStart() const noexcept;
  std::size_t ResetRow() const noexcept;

  ReadingStats* reading_ = nullptr;
  BookShelf* shelf_ = nullptr;
  std::uint64_t now_ = 0;
  enum class State : std::uint8_t { kEmpty, kHistory, kReadFailed };
  State state_ = State::kEmpty;
  bool failed_ = false;
  bool cleared_ = false;
};

}  // namespace bn::reader
