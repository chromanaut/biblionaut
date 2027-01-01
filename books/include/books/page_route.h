#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "books/page_finder.h"
#include "books/page_history.h"
#include "layout/chapter_lines.h"

namespace bn::reader {

// Page destinations between two completed refreshes. Only the viewer knows
// which page reached the panel. See docs/page-route.md.
class PageRoute final {
 public:
  using Goal = PageFinder::Goal;
  static constexpr std::size_t kCapacity = 16;
  // What was requested, which the viewer does when it can.
  enum class Asked : std::uint8_t {
    kNothing,
    kNextPage,
    kPreviousPage,
    kNextChapter,
    kPreviousChapter,
    kMenu,    // Open the menu.
    kBook,    // On a tour, open the next book.
    kEntry,   // Show the page where the entry chosen in the contents begins.
    kAgain,   // Lay out the page shown before the menu again, about its place, with what was chosen.
    kReturn,  // Show the page shown before the menu again.
  };

  // The last leg leads to the pending page. The earlier ones lead to the
  // pages skipped since the panel last showed a page.
  struct Leg {
    Goal goal;
    Asked asked = Asked::kNothing;
    bool asShown = false;
  };

  struct Page {
    std::size_t chapter = 0;
    layout::ChapterPlace first;
    layout::ChapterPlace next;
    bool note = false;
    // A different layout can move the end of a remembered page.
    bool sameLayout = true;
    // The line that the page must hold in another layout, if not its first.
    std::optional<layout::ChapterPlace> line = std::nullopt;
  };

  // The first page of a newly opened book has no displayed predecessor.
  // A reversal may retrace even a full route when there is one.
  enum class Progress : std::uint8_t { kFinding, kDrawing, kDrawn };
  enum class Decision : std::uint8_t { kWait, kAdvance, kReverse };
  Decision Pending(Asked asked, Progress progress, bool fromShown) const noexcept;
  bool Reverses(Asked asked) const noexcept;
  bool SinglePageForward() const noexcept { return count_ == 1 && legs_[0].asked == Asked::kNextPage; }
  bool Full() const noexcept { return count_ == legs_.size(); }
  // What the press for the pending page requested, or kNothing without a leg.
  Asked LastAsked() const noexcept { return count_ == 0 ? Asked::kNothing : legs_[count_ - 1].asked; }
  // Whether a press requests what follows the page it is made on.
  static constexpr bool Forward(Asked asked) noexcept {
    return asked == Asked::kNextPage || asked == Asked::kNextChapter;
  }
  void Clear() noexcept { count_ = 0; }
  void Start(const Leg& leg) noexcept {
    legs_[0] = leg;
    count_ = 1;
  }
  // A null result leaves the route unchanged. The caller handles menu
  // and book requests itself and checks for room before taking a press.
  const Leg* Append(Asked asked, Page page, std::size_t entryChapter, bool hasId) noexcept;
  const Leg* Back() noexcept;
  Leg Previous(Page page) const noexcept;
  static Goal ReturnTo(Page page, bool changed) noexcept;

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
