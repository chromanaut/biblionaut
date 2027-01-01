#include "books/page_route.h"

#include <cstddef>

namespace bn::reader {

namespace {
using Entry = PageFinder::Entry;
}

PageRoute::Decision PageRoute::Pending(Asked asked, Progress progress, bool fromShown) const noexcept {
  if (asked == Asked::kMenu || asked == Asked::kLibrary || asked == Asked::kNothing) {
    return Decision::kWait;
  }
  if (fromShown && Reverses(asked)) {
    return Decision::kReverse;
  }
  // Until there is a page to return to, skips only a page that is fully drawn.
  if (Full() || progress == Progress::kFinding || (!fromShown && progress != Progress::kDrawn)) {
    return Decision::kWait;
  }
  return Decision::kAdvance;
}

PageRoute::Leg PageRoute::Previous(Page page) const noexcept {
  if (page.sameLayout) {
    if (const auto before = history_.Before(page.chapter, page.first)) {
      return {.goal = *before, .asked = Asked::kPreviousPage, .asShown = true};
    }
  }
  // Before chapter 0, the chapter's number wraps around, and the finder rejects
  // it. The note about a refused chapter is at the chapter's start. The note
  // about a chapter that was cut short is at its end, after the chapter's last
  // page.
  const Goal goal = page.first == layout::ChapterPlace{}
                        ? Goal{.chapter = page.chapter - 1, .entry = Entry::kEnd, .place = {}, .direction = -1}
                        : Goal{.chapter = page.chapter, .entry = Entry::kUp, .place = page.first, .direction = -1};
  return {.goal = goal, .asked = Asked::kPreviousPage};
}

PageRoute::Goal PageRoute::ReturnTo(Page page, bool changed) noexcept {
  return {.chapter = page.chapter,
          .entry = changed ? Entry::kAbout : Entry::kDown,
          .place = changed && page.line ? *page.line : page.first,
          .direction = 0};
}

const PageRoute::Leg* PageRoute::Append(Asked asked, Page page, std::size_t entryChapter, bool hasId) noexcept {
  if (Full()) {
    return nullptr;
  }
  Leg leg{.goal = {}, .asked = asked};
  switch (asked) {
    case Asked::kNextPage:
      if (!page.note) {
        leg.goal = {.chapter = page.chapter, .entry = Entry::kDown, .place = page.next, .direction = 1};
        break;
      }
      // A note about a chapter is the chapter's last page.
      [[fallthrough]];
    case Asked::kNextChapter:
      leg.goal = {.chapter = page.chapter + 1, .entry = Entry::kStart, .place = {}, .direction = 1};
      break;
    case Asked::kPreviousPage:
      leg = Previous(page);
      break;
    case Asked::kPreviousChapter:
      leg.goal = {.chapter = page.chapter - 1, .entry = Entry::kStart, .place = {}, .direction = -1};
      break;
    case Asked::kEntry:
      leg.goal = {.chapter = entryChapter, .entry = hasId ? Entry::kAbout : Entry::kStart, .place = {}, .direction = 1};
      break;
    case Asked::kAgain:
    case Asked::kReturn:
      leg.goal = ReturnTo(page, asked == Asked::kAgain);
      break;
    case Asked::kNothing:
    case Asked::kMenu:
    case Asked::kLibrary:
    case Asked::kBook:
      return nullptr;
  }
  legs_[count_] = leg;
  return &legs_[count_++];
}

const PageRoute::Leg* PageRoute::Back() noexcept {
  if (count_ < 2) {
    return nullptr;
  }
  --count_;
  return &legs_[count_ - 1];
}

bool PageRoute::Reverses(Asked asked) const noexcept {
  if (count_ == 0) {
    return false;
  }
  const Asked before = legs_[count_ - 1].asked;
  return (asked == Asked::kNextPage && before == Asked::kPreviousPage) ||
         (asked == Asked::kPreviousPage && before == Asked::kNextPage) ||
         (asked == Asked::kNextChapter && before == Asked::kPreviousChapter) ||
         (asked == Asked::kPreviousChapter && before == Asked::kNextChapter);
}

}  // namespace bn::reader
