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

// Prepares the page after the page shown, and counts the pages of the chapter.
// docs/page-preparation.md explains the design.
//
// The book viewer calls DrawStep(), CountStep(), and SaveStep() in turns in
// which it has nothing more urgent to do, and LoadStep() before it draws the
// first page of a chapter. When a press comes, it calls Take() or Discard().
// Before the finder lays out a requested page, it calls AlignStep(), which can
// replace the page with a counted one.
//
// Used by one task.
class PagePreparation final {
 public:
  // The arguments must outlast this object.
  PagePreparation(PageFinder& finder, const layout::FaceSetting& setting, core::Clock& clock, core::TraceStream& stream,
                  core::Storage& storage) noexcept
      : finder_(finder),
        setting_(setting),
        clock_(clock),
        stream_(stream),
        index_(storage),
        section_(storage, stream) {}

  // The stage of the next page.
  enum class DrawnAhead : std::uint8_t {
    kNone,       // Not begun.
    kDrawing,    // The viewer is drawing its text.
    kPicturing,  // PagePictures is making its pictures.
    kDrawn,      // The drawing is ready, and waits until the panel is idle.
    kWriting,    // The panel is writing it into the controller's memory.
    kDone,       // The preparation is complete.
  };

  // The work on the last page that the viewer prepared, for the log.
  struct WorkAhead {
    std::uint64_t drawnUs = 0;    // The time to draw the text.
    std::uint64_t madeUs = 0;     // The time to make the pictures.
    std::uint64_t writtenUs = 0;  // The time to write the page to the panel.
    bool made = false;            // Whether the page has pictures to make.
    bool written = false;         // Whether the panel accepted the page.
  };

  // Ends the preparation, and returns its stage. The caller completes the page
  // from that stage, or discards the page. If the preparation had begun, the
  // glyph list does not match the page shown until the viewer draws another
  // page (ListMatchesPage()).
  DrawnAhead Take() noexcept;
  void Discard() noexcept { Take(); }
  // Call this when the viewer has put something else in the glyph list.
  void AbandonList() noexcept { listStale_ = true; }
  // Call this when the glyph list holds the whole page that the viewer is about
  // to show.
  void ListReady() noexcept { listStale_ = false; }
  // Returns whether the glyph list holds the page shown.
  bool ListMatchesPage() const noexcept { return !listStale_ && drawnAhead_ == DrawnAhead::kNone; }
  void PanelFailed() noexcept;
  // Returns whether the panel has written the whole next page into the
  // controller's memory.
  bool Written() const noexcept { return drawnAhead_ == DrawnAhead::kDone && ahead_.written; }
  const WorkAhead& Work() const noexcept { return ahead_; }

  // The result of a step of drawing a page.
  enum class Drawing : std::uint8_t {
    kMore,
    kDone,
    kNotRead,  // The viewer could not read the chapter, so the page is incomplete.
  };

  // Returns whether the finder has laid out the page after the page shown, and
  // its preparation is not complete. The page shown is in `chapter` and ends at
  // `first`. The page after it can be in the next chapter.
  bool NeedsDrawing(std::size_t chapter, layout::ChapterPlace first) const noexcept;
  // Returns whether DrawStep() has work that does not have to wait for the
  // panel.
  bool DrawReady(const ui::GlyphPanel& panel, const core::Display& display) const noexcept;
  // Prepares the page that the finder has laid out, until the clock reads
  // `until`. `draw(begin)` does one step of drawing the text and returns a
  // Drawing. `begin` is true for the first step of a page. After kNotRead,
  // DrawStep() discards the drawing and the finder closes the chapter. Returns
  // false if the panel fails.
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
      // This page ends where the following page starts, and the count may lack
      // that start.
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

  // The longest time that a page waits for the chapter's count after a change
  // of size, typeface, or margin. It includes the save of the previous count.
  static constexpr std::uint64_t kCountFirstUs = 1'000'000;
  // After this time, the page waits only if the count is fast enough to reach
  // the page's line, and then the chapter's end, within kCountFirstUs.
  static constexpr std::uint64_t kJudgeCountUs = 200'000;

  // Returns the goal of the counted page that holds the line of `goal`, or the
  // line above it for a page up. `left` is whether `goal` is the place where
  // the reader left the book. Returns nothing if the count does not know the
  // page, or if the viewer should use `goal` itself: for the next page, a
  // chapter's start, a heading in the table of contents, or a saved place at
  // which a counted page begins.
  std::optional<PageFinder::Goal> CountedGoal(const PageFinder::Goal& goal, bool left) const noexcept;
  enum class Aligning : std::uint8_t {
    kMore,
    kRedirected,  // The finder has begun another search. Continue with that.
    kDone,        // The finder can lay out the page.
  };
  // Call this when a search begins.
  void BeginAligning() noexcept {
    aligned_ = countedFirst_ = false;
    alignBy_ = 0;
  }
  // Looks for the counted page for `goal`, until the clock reads `until`. Call
  // it after the finder has opened the chapter and before it lays out the page,
  // until it returns something other than kMore. It loads the chapter's count,
  // and after a change of size, typeface, or margin it counts for up to
  // kCountFirstUs.
  [[nodiscard]] Aligning AlignStep(const BookShelf& shelf, const PageFinder::Goal& goal, bool left,
                                   std::uint64_t until) noexcept;
  // Returns the line that the viewer should look for when it lays out `page` in
  // another layout. It is the line for which AlignStep() last found a counted
  // page, if `page` holds that line, and otherwise the first line of `page`.
  layout::ChapterPlace LineToKeep(std::size_t chapter, const layout::ChapterPage& page) const noexcept;

  // Returns whether to call LoadStep() before the viewer draws a page of
  // `chapter`. Returns false during a save, which uses the only array of page
  // starts, and for a chapter of which only the start is imported.
  bool NeedsLoad(std::size_t chapter) const noexcept {
    return !Saving() && count_.Chapter() != chapter && !finder_.HasStart(chapter);
  }
  // Does one step of loading the saved count of `chapter`, and compares it with
  // `page`. Call it while NeedsLoad() is true.
  void LoadStep(const BookShelf& shelf, std::size_t chapter, const layout::ChapterPage& page) noexcept;
  // Cancels a load, and frees what SectionPages uses. If `turning` is true, for
  // a page turn, SectionPages only pauses.
  void CancelLoad(bool turning = false) noexcept;
  bool Saving() const noexcept { return indexState_ == IndexState::kPending || indexState_ == IndexState::kSaving; }
  // Does one step of saving the count. Call it while Saving() is true.
  void SaveStep() noexcept;
  // Forgets the count, because the book or the layout has changed. An
  // unfinished save continues, but NumberOf() and SectionNumber() return
  // nothing.
  void LeaveCount() noexcept;
  // Call this when the viewer leaves the book.
  void LeaveBook() noexcept {
    Discard();
    LeaveCount();
    kept_.reset();
  }
  // Forgets the count, and abandons a save. Call it before the viewer looks for
  // a replacement card.
  void ResetCount() noexcept;
  // Counts the chapter again if `page` contradicts a count from the card.
  void CheckPage(std::size_t chapter, const layout::ChapterPage& page) noexcept;
  // Call this when the panel has shown a page. It renews the time for counting.
  void PageShown() noexcept {
    countOnPageUs_ = 0;
    if (!Saving()) {
      count_.Resume();
    }
  }
  // Adds the boundaries of a page that the finder has laid out to the count.
  void Remember(std::size_t chapter, const layout::ChapterPage& page) noexcept;
  // Returns the page's number in its chapter, if the count knows it.
  std::optional<PageCount::Number> NumberOf(std::size_t chapter, const layout::ChapterPage& page) const noexcept {
    return retired_ ? std::nullopt : count_.NumberOf(chapter, page);
  }
  // Returns the page's number in its section, if SectionPages knows it.
  std::optional<PageCount::Number> SectionNumber(BookShelf& shelf, std::size_t chapter, const ChapterTitles& titles,
                                                 const layout::ChapterPage& page) noexcept {
    return retired_
               ? std::nullopt
               : section_.Number(shelf, chapter, titles.SectionAt(page.first), count_, page,
                                 location_ && location_->entry.chapter == chapter ? std::optional(location_->entry.key)
                                                                                  : std::nullopt);
  }
  // Does one step of loading the saved counts of the section's other documents.
  // Returns false when it has finished, or after `budget` microseconds in all.
  bool RestoreSectionStep(BookShelf& shelf, std::size_t chapter, const ChapterTitles& titles,
                          const layout::ChapterPage& page, std::uint64_t budget) noexcept;
  void InterruptSection() noexcept { section_.Interrupt(); }
  void Imported() noexcept { section_.Imported(); }
  // Returns whether CountStep() has work to do for the page shown, which ends
  // at `next`, and has used less than `budget` microseconds since PageShown().
  bool CanCount(std::size_t chapter, layout::ChapterPlace next, std::uint64_t budget) const noexcept;
  // Counts pages of the chapter, or finds missing numbers near `page`, until
  // the clock reads `until`. Discards a drawing of the next page if its number
  // is wrong, or if it lacks a number that the count has found.
  void CountStep(std::size_t chapter, const layout::ChapterPage& page, std::uint64_t until) noexcept;

 private:
  bool FinishDrawing(std::uint64_t began, std::uint64_t until, PagePictures& pictures, ui::GlyphPanel& panel,
                     const core::Display& display) noexcept;
  void Recount(std::size_t chapter) noexcept;
  // Returns whether the finder has laid out the page that begins at `next`, in
  // the same chapter. The next page can also be the first page of the next
  // chapter, which this chapter's count does not include.
  bool AheadInChapter(std::size_t chapter, layout::ChapterPlace next) const noexcept {
    return finder_.AheadSet(chapter, next) && finder_.AheadChapter() == chapter;
  }
  // Returns the place that the count must reach to number the page shown, which
  // ends at `next`, and the next page. This is the end of the next page if the
  // finder has laid it out in this chapter, and otherwise `next`. A page's
  // number depends on where the page ends.
  layout::ChapterPlace CountTo(std::size_t chapter, layout::ChapterPlace next) const noexcept;
  // Returns whether the viewer has begun to draw the next page, and the count
  // knows its number.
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
  bool aligned_ = false;       // AlignStep() has set the final goal of the search.
  bool countedFirst_ = false;  // AlignStep() has used the finder to count.
  std::uint64_t restoreUntil_ = 0;
  // The time for the current count, or for the current search for missing
  // starts.
  std::uint64_t countUs_ = 0;
  // The time for counting since PageShown().
  std::uint64_t countOnPageUs_ = 0;
  // Returns whether a count that has reached `reached` will reach `wanted` in
  // time, if it continues at the same number of blocks per second.
  bool WorthWaiting(layout::ChapterPlace reached, layout::ChapterPlace wanted) const noexcept;

  // The time at which AlignStep() stops waiting for the count, or 0 before it
  // waits.
  std::uint64_t alignBy_ = 0;
  // The line for which AlignStep() last found a counted page.
  struct KeptLine {
    std::size_t chapter = 0;
    layout::ChapterPlace place;
  };
  std::optional<KeptLine> kept_;
};

}  // namespace bn::reader
