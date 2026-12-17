#pragma once

#include <array>
#include <cstddef>
#include <optional>

#include "layout/chapter_lines.h"
#include "reader/page_finder.h"

namespace bn::reader {

// Remembers how the finder laid out pages that reached the panel. Filling a
// page upward from its end can give it a different first line, so Up needs
// the original direction as well as the page boundaries (docs/page-history.md).
class PageHistory {
 public:
  static constexpr std::size_t kCapacity = 32;

  // Remember each range once. Only the last page of a whole chapter can
  // precede the start of the next one without an intervening note.
  void Remember(std::size_t chapter, const layout::ChapterPage& page, bool endsChapter) noexcept;
  // The newest matching page, or no goal if the finder must work backward
  // from the current page without help from the history.
  std::optional<PageFinder::Goal> Before(std::size_t chapter, layout::ChapterPlace first) const noexcept;
  // A new book or a change in layout invalidates all the saved boundaries.
  void Clear() noexcept;

 private:
  struct Page {
    std::size_t chapter = 0;
    layout::ChapterPlace first;
    layout::ChapterPlace next;
    bool filledDown = true;
    bool endsChapter = false;
  };
  std::array<Page, kCapacity> pages_{};
  std::size_t count_ = 0;
  std::size_t writeAt_ = 0;
};

}  // namespace bn::reader
