#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "books/page_finder.h"
#include "books/page_history.h"
#include "layout/chapter_lines.h"

namespace bn::reader {

// Records the requests that the viewer has begun since the panel last showed a
// page of the book, so that an opposite press can return to the page
// where the last request began.
// Makes a goal for the page finder from each request, and decides what to do
// with a press while a page is pending. Call Clear() when the panel shows a
// page. See docs/page-route.md.
class PageRoute final {
 public:
  using Goal = PageFinder::Goal;
  static constexpr std::size_t kCapacity = 16;
  // A request, which the viewer carries out when it can.
  enum class Asked : std::uint8_t {
    kNothing,
    kNextPage,
    kPreviousPage,
    kNextChapter,
    kPreviousChapter,
    kMenu,     // Open the menu.
    kLibrary,  // Leave the book for the library.
    kBook,     // On a tour, open the next book.
    kEntry,    // Show the page of the entry chosen in the table of contents.
    kAgain,    // After the menu, lay out the page at the same place with the new choices.
    kReturn,   // After the menu or the library, show the same page again.
  };

  // One request and its goal. The last leg leads to the pending page, and the
  // earlier legs lead to the pages that the viewer skipped.
  struct Leg {
    Goal goal;
    Asked asked = Asked::kNothing;
    bool asShown = false;  // Whether the goal is from the history.
  };

  struct Page {
    std::size_t chapter = 0;
    layout::ChapterPlace first;
    layout::ChapterPlace next;
    bool note = false;
    // Whether the pages in the history have the layout of this page.
    bool sameLayout = true;
    // The line that the page must hold in another layout, if not its first.
    std::optional<layout::ChapterPlace> line = std::nullopt;
  };

  // The viewer's progress with the pending page.
  enum class Progress : std::uint8_t { kFinding, kDrawing, kDrawn };
  enum class Decision : std::uint8_t {
    kWait,     // Keep the press until the page is ready.
    kAdvance,  // Skip the page, and call Append() for the press.
    kReverse,  // Abandon the page, and call Back().
  };
  // Decides what to do with a press while a page is pending. `fromShown` is
  // whether the panel has shown a page of this book that the viewer can return
  // to.
  Decision Pending(Asked asked, Progress progress, bool fromShown) const noexcept;
  // Returns whether `asked` is the opposite of the last leg's request.
  bool Reverses(Asked asked) const noexcept;
  // Returns whether the route is a single request for the next page.
  bool SinglePageForward() const noexcept { return count_ == 1 && legs_[0].asked == Asked::kNextPage; }
  bool Full() const noexcept { return count_ == legs_.size(); }
  // Returns the request for the pending page, or kNothing if there is no leg.
  Asked LastAsked() const noexcept { return count_ == 0 ? Asked::kNothing : legs_[count_ - 1].asked; }
  // Returns whether `asked` is for the next page or the next chapter.
  static constexpr bool Forward(Asked asked) noexcept {
    return asked == Asked::kNextPage || asked == Asked::kNextChapter;
  }
  // Removes all legs, and keeps the history.
  void Clear() noexcept { count_ = 0; }
  // Replaces the route with one leg.
  void Start(const Leg& leg) noexcept {
    legs_[0] = leg;
    count_ = 1;
  }
  // Adds a leg for `asked` from `page`, and returns it. For kEntry,
  // `entryChapter` is the entry's chapter, and `hasId` is whether the entry
  // points to an id. Returns null, and adds nothing, if the route is full, or
  // for kNothing, kMenu, and kBook, which the caller handles.
  const Leg* Append(Asked asked, Page page, std::size_t entryChapter, bool hasId) noexcept;
  // Removes the last leg, and returns the previous leg. Returns null, and
  // removes nothing, if the route has fewer than two legs.
  const Leg* Back() noexcept;
  // Returns the leg to the page before `page`, without adding it.
  Leg Previous(Page page) const noexcept;
  // Returns the goal that shows `page` again, or lays it out again about the
  // same place if `changed` is true.
  static Goal ReturnTo(Page page, bool changed) noexcept;

  // See PageHistory::Remember().
  void Remember(std::size_t chapter, const layout::ChapterPage& page, bool endsChapter) noexcept {
    history_.Remember(chapter, page, endsChapter);
  }
  void ForgetHistory() noexcept { history_.Clear(); }

 private:
  std::array<Leg, kCapacity> legs_{};
  std::size_t count_ = 0;
  PageHistory history_;
};

}  // namespace bn::reader
