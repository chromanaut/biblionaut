#pragma once

#include <array>
#include <cstddef>
#include <optional>

#include "books/page_finder.h"
#include "layout/chapter_lines.h"

namespace bn::reader {

// Records how the finder laid out the pages that the panel has shown, so that
// the viewer can show the same page when the reader turns back. A record
// includes the direction of layout, because the same page can have a different
// first line if the finder fills it upward. See docs/page-history.md.
class PageHistory {
 public:
  static constexpr std::size_t kCapacity = 32;

  // Records a page of text that the panel has shown. Does nothing if the page
  // is already recorded. `endsChapter` is whether it is the last page of a
  // chapter that the importer imported whole. After any other last page, a note
  // comes before the next chapter.
  void Remember(std::size_t chapter, const layout::ChapterPage& page, bool endsChapter) noexcept;
  // Returns the goal that shows the recorded page just before the place `first`
  // in `chapter`, or nothing if the history has no such page.
  std::optional<PageFinder::Goal> Before(std::size_t chapter, layout::ChapterPlace first) const noexcept;
  // Forgets all pages. Call this when the book or the layout changes.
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
