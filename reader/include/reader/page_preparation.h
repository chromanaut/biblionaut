#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>

#include "books/chapter_titles.h"
#include "books/page_count.h"
#include "books/page_finder.h"
#include "books/page_index.h"
#include "books/page_pictures.h"
#include "books/section_pages.h"
#include "core/clock.h"
#include "core/display.h"
#include "core/storage.h"
#include "core/trace_stream.h"
#include "core/work_slice.h"
#include "layout/chapter_lines.h"
#include "layout/face_setting.h"
#include "ui/glyph_panel.h"

namespace bn::reader {

class BookShelf;

// One reading session's work on the pages around the one shown. The finder
// owns the layouts. This owns the drawing in progress, its timings and the
// page count, which can make a completed drawing stale and which says where
// the page that the viewer looks for begins. See docs/page-preparation.md.
class PagePreparation final {
 public:
  PagePreparation(PageFinder& finder, const layout::FaceSetting& setting, core::Clock& clock, core::TraceStream& stream,
                  core::Storage& storage) noexcept
      : finder_(finder),
        setting_(setting),
        clock_(clock),
        stream_(stream),
        index_(storage),
        section_(storage, stream) {}

  // How far the viewer has drawn the page after the one shown ahead.
  enum class DrawnAhead : std::uint8_t {
    kNone,       // Not begun.
    kDrawing,    // The drawer is placing its glyphs.
    kPicturing,  // The viewer is making its pictures.
    kDrawn,      // Drawn, and waiting for the panel to be at rest, so that the panel can write it ahead.
    kWriting,    // The panel is writing it ahead of showing it.
    kDone,       // The viewer has done all the work on it that it does ahead.
  };

  // The work that the viewer did on a page while it drew the page ahead: how
  // long drawing the page, making its pictures and writing it took; whether the
  // viewer began its pictures; and whether the panel accepted the page to write
  // ahead.
  struct WorkAhead {
    std::uint64_t drawnUs = 0;
    std::uint64_t madeUs = 0;
    std::uint64_t writtenUs = 0;
    bool made = false;
    bool written = false;
  };

  // Taking the drawing transfers even a partial page to the foreground.
  // Until a fresh page is drawn the list cannot be used for the sleep band.
  DrawnAhead Take() noexcept;
  void Discard() noexcept { Take(); }
  void AbandonList() noexcept { listStale_ = true; }
  void ListReady() noexcept { listStale_ = false; }
  bool ListMatchesPage() const noexcept { return !listStale_ && drawnAhead_ == DrawnAhead::kNone; }
  void PanelFailed() noexcept;
  bool Written() const noexcept { return drawnAhead_ == DrawnAhead::kDone && ahead_.written; }
  const WorkAhead& Work() const noexcept { return ahead_; }

  // What a step of drawing a page came to.
  enum class Drawing : std::uint8_t {
    kMore,     // There is more of the page to draw.
    kDone,     // The page is drawn whole.
    kNotRead,  // The drawer could not read the page's chapter again, so the page is not whole.
  };

  bool NeedsDrawing(std::size_t chapter, layout::ChapterPlace first) const noexcept;
  bool DrawReady(const ui::GlyphPanel& panel, const core::Display& display) const noexcept;
  // Draw one step with the viewer's usual page renderer, which returns a
  // Drawing. Only the first call starts a drawing. False from DrawStep reports
  // a panel failure. A page that is not whole is never kept: it is discarded,
  // and the finder closes the chapter, so that nothing else is done ahead until
  // the next press finds and draws the page from the beginning.
  template <typename Draw>
  [[nodiscard]] bool DrawStep(std::uint64_t until, PagePictures& pictures, ui::GlyphPanel& panel,
                              const core::Display& display, Draw draw) noexcept {
    const std::uint64_t began = clock_.NowUs();
    const bool begin = drawnAhead_ == DrawnAhead::kNone;
    if (begin) {
      listStale_ = false;
      finder_.CopyAhead();
      finder_.DrawnAhead(true);
      CheckPage(finder_.Chapter(), finder_.AheadPage());
      // Its end can supply the start that its own number needs.
      Remember(finder_.Chapter(), finder_.AheadPage());
      ahead_ = {};
      drawnAhead_ = DrawnAhead::kDrawing;
    }
    if (drawnAhead_ != DrawnAhead::kDrawing) {
      return FinishDrawing(began, until, pictures, panel, display);
    }
    const auto drawing = core::RunSlice({clock_, until}, Drawing::kMore,
                                        [&draw, first = begin]() mutable { return draw(std::exchange(first, false)); });
    ahead_.drawnUs += clock_.NowUs() - began;
    if (drawing == Drawing::kNotRead) {
      Discard();
      static_cast<void>(finder_.DrawingFailed());
    } else if (drawing == Drawing::kDone) {
      if (pictures.Any()) {
        pictures.BeginMaking();
        ahead_.made = true;
        drawnAhead_ = DrawnAhead::kPicturing;
      } else {
        drawnAhead_ = DrawnAhead::kDrawn;
      }
    }
    return true;
  }

  // How long a page laid out again in another size, face or margin waits at
  // most for the chapter's count, and for the save of the count before it
  // (AlignStep()).
  static constexpr std::uint64_t kCountFirstUs = 1'000'000;
  // After this long, the page waits on only if the count, at the rate so far,
  // will get where it has to in that time.
  static constexpr std::uint64_t kJudgeCountUs = 200'000;

  // Down from a page ends where the next counted page begins. Every other way
  // to a page could begin it between two counted pages: up from a place or a
  // chapter's end, about a place in another layout, and at the place where the
  // book was left (`left`). For those, returns the goal of the counted page
  // that holds the page's line, or the line above for a page up. Returns
  // nothing for a goal that needs no other, where the viewer should show the
  // page as the goal says, or where the count does not know the page.
  std::optional<PageFinder::Goal> CountedGoal(const PageFinder::Goal& goal, bool left) const noexcept;
  // A turn of finding that counted page once the finder has opened the
  // chapter, before the pager lays out the page: loads the chapter's count from
  // the card, or, for a page in another layout, counts for up to kCountFirstUs.
  // Call BeginAligning() where a search begins, and AlignStep() until it
  // returns something other than kMore.
  enum class Aligning : std::uint8_t {
    kMore,        // There is more to do.
    kRedirected,  // The finder searches again, for the counted page or, where there is none, the same page.
    kDone,        // The pager can lay out the page.
  };
  void BeginAligning() noexcept {
    aligned_ = countedFirst_ = false;
    alignBy_ = 0;
  }
  [[nodiscard]] Aligning AlignStep(const BookShelf& shelf, const PageFinder::Goal& goal, bool left,
                                   std::uint64_t until) noexcept;
  // The line that `page` must hold in another layout: its first, unless the page
  // was found for a line further down it. Without that, each change of size
  // could move the reader back by most of a page.
  layout::ChapterPlace LineToKeep(std::size_t chapter, const layout::ChapterPage& page) const noexcept;

  // Load before drawing the first footer. A save holds the same buffer,
  // so a press during a save can defer the lookup until the next idle turn.
  // A chapter of which only the start is imported has no count.
  bool NeedsLoad(std::size_t chapter) const noexcept {
    return !Saving() && count_.Chapter() != chapter && !finder_.HasStart(chapter);
  }
  void LoadStep(const BookShelf& shelf, std::size_t chapter, const layout::ChapterPage& page) noexcept;
  void CancelLoad(bool turning = false) noexcept;
  bool Saving() const noexcept { return indexState_ == IndexState::kPending || indexState_ == IndexState::kSaving; }
  void SaveStep() noexcept;
  // A new book or layout must not see the old count, even for the same
  // chapter number. Let an outstanding save finish with the only array.
  void LeaveCount() noexcept;
  // Leave everything of the book before.
  void LeaveBook() noexcept {
    Discard();
    LeaveCount();
    kept_.reset();
  }
  // Drop even an outstanding save when leaving the card.
  void ResetCount() noexcept;
  void CheckPage(std::size_t chapter, const layout::ChapterPage& page) noexcept;
  void PageShown() noexcept {
    countOnPageUs_ = 0;
    if (!Saving()) {
      count_.Resume();
    }
  }
  void Remember(std::size_t chapter, const layout::ChapterPage& page) noexcept;
  std::optional<PageCount::Number> NumberOf(std::size_t chapter, const layout::ChapterPage& page) const noexcept {
    return retired_ ? std::nullopt : count_.NumberOf(chapter, page);
  }
  std::optional<PageCount::Number> SectionNumber(BookShelf& shelf, std::size_t chapter, const ChapterTitles& titles,
                                                 const layout::ChapterPage& page) noexcept {
    return retired_
               ? std::nullopt
               : section_.Number(shelf, chapter, titles.SectionAt(page.first), count_, page,
                                 location_ && location_->entry.chapter == chapter ? std::optional(location_->entry.key)
                                                                                  : std::nullopt);
  }
  bool RestoreSectionStep(BookShelf& shelf, std::size_t chapter, const ChapterTitles& titles,
                          const layout::ChapterPage& page, std::uint64_t budget) noexcept;
  void InterruptSection() noexcept { section_.Interrupt(); }
  void Imported() noexcept { section_.Imported(); }
  // Whether to count for the page shown, which ends at `next`.
  bool CanCount(std::size_t chapter, layout::ChapterPlace next, std::uint64_t budget) const noexcept;
  void CountStep(std::size_t chapter, const layout::ChapterPage& page, std::uint64_t until) noexcept;

 private:
  bool FinishDrawing(std::uint64_t began, std::uint64_t until, PagePictures& pictures, ui::GlyphPanel& panel,
                     const core::Display& display) noexcept;
  void Recount(std::size_t chapter) noexcept;
  // Whether the page after the one that ends at `next` is laid out ahead in the
  // same chapter. It can also be the first page of the next chapter, whose
  // places say nothing about this chapter's count.
  bool AheadInChapter(std::size_t chapter, layout::ChapterPlace next) const noexcept {
    return finder_.AheadSet(chapter, next) && finder_.AheadChapter() == chapter;
  }
  // How far the count must know the page starts while the page that ends at
  // `next` is shown: to the end of the page after it, whose number depends on
  // where that page ends, or to `next` where no page after it is laid out in
  // the chapter.
  layout::ChapterPlace CountTo(std::size_t chapter, layout::ChapterPlace next) const noexcept;
  // Whether the page after in the chapter, drawn ahead in full or in part, has a
  // number.
  bool AheadHasNumber(std::size_t chapter, layout::ChapterPlace next) const noexcept;
  void SayNotCounted(std::size_t chapter, bool unheld, std::size_t page) noexcept;
  PageFinder& finder_;
  const layout::FaceSetting& setting_;
  core::Clock& clock_;
  core::TraceStream& stream_;
  WorkAhead ahead_;
  DrawnAhead drawnAhead_ = DrawnAhead::kNone;
  bool listStale_ = false;
  PageCount count_;
  PageIndex index_;
  SectionPages section_;
  void ClearDocument() noexcept;
  struct CountLocation {
    std::string epubPath;
    PageIndexEntry entry;
  };
  std::optional<CountLocation> location_;
  bool retired_ = false;
  bool trySection_ = false;
  enum class IndexState : std::uint8_t { kNone, kLoading, kRestored, kPending, kSaving };
  IndexState indexState_ = IndexState::kNone;
  // The search has its final goal, and it has used the pager to count.
  bool aligned_ = false;
  bool countedFirst_ = false;
  std::uint64_t restoreUntil_ = 0;
  // Time spent on the initial count or the current search for missing
  // starts, and the part of the budget used since the last page was shown.
  std::uint64_t countUs_ = 0;
  std::uint64_t countOnPageUs_ = 0;
  // Whether a count that has reached one place will reach another before the
  // page stops waiting, judged by the blocks between them.
  bool WorthWaiting(layout::ChapterPlace reached, layout::ChapterPlace wanted) const noexcept;

  // When the search stops waiting for the count, or zero before it has begun
  // to wait.
  std::uint64_t alignBy_ = 0;
  // The line for which the viewer last looked for a counted page.
  struct KeptLine {
    std::size_t chapter = 0;
    layout::ChapterPlace place;
  };
  std::optional<KeptLine> kept_;
};

}  // namespace bn::reader
