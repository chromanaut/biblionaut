#pragma once

#include <cstddef>
#include <cstdint>

#include "reader/reading_stats.h"
#include "ui/menu.h"

namespace bn::reader {

// Read-only rows for all books. The viewer stays paused while the tab is
// open. Use one time for all rows, even when paging across midnight.
struct LibraryStats {
  const ReadingStats* reading = nullptr;  // Null if the card could not be read.
  std::uint64_t now = 0;

  std::size_t Count() const noexcept;
  ui::MenuItem ItemAt(std::size_t index) const noexcept;
  ui::MenuHeading HeadingAt(std::size_t index) const;
  ui::MenuText TextAt(std::size_t index) const;

 private:
  std::size_t SummaryStart() const noexcept;
};

}  // namespace bn::reader
