#include "reader/page_history.h"

#include <algorithm>
#include <cstddef>
#include <optional>

#include "layout/chapter_lines.h"
#include "reader/page_finder.h"

namespace bn::reader {

void PageHistory::Remember(std::size_t chapter, const layout::ChapterPage& page, bool endsChapter) noexcept {
  for (std::size_t i = 0; i < count_; ++i) {
    const Page& shown = pages_[i];
    if (shown.chapter == chapter && shown.first == page.first && shown.next == page.next) {
      return;
    }
  }
  pages_[writeAt_] = Page{.chapter = chapter,
                          .first = page.first,
                          .next = page.next,
                          .filledDown = page.filledDown,
                          .endsChapter = endsChapter};
  writeAt_ = (writeAt_ + 1) % kCapacity;
  count_ = std::min(count_ + 1, kCapacity);
}

std::optional<PageFinder::Goal> PageHistory::Before(std::size_t chapter, layout::ChapterPlace first) const noexcept {
  const bool atStart = first == layout::ChapterPlace{};
  for (std::size_t back = 1; back <= count_; ++back) {
    const Page& page = pages_[(writeAt_ + kCapacity - back) % kCapacity];
    const bool before =
        atStart ? page.endsChapter && page.chapter + 1 == chapter : page.chapter == chapter && page.next == first;
    if (before) {
      return PageFinder::Goal{.chapter = page.chapter,
                              .entry = page.filledDown ? PageFinder::Entry::kDown : PageFinder::Entry::kUp,
                              .place = page.filledDown ? page.first : page.next,
                              .direction = -1};
    }
  }
  return std::nullopt;
}

void PageHistory::Clear() noexcept {
  count_ = 0;
  writeAt_ = 0;
}

}  // namespace bn::reader
