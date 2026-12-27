#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

#include "core/clock.h"
#include "core/display.h"
#include "core/storage.h"
#include "core/trace_stream.h"
#include "layout/chapter_lines.h"
#include "layout/face_setting.h"
#include "reader/chapter_titles.h"
#include "reader/page_count.h"
#include "reader/page_finder.h"
#include "reader/page_index.h"
#include "reader/page_pictures.h"
#include "reader/section_pages.h"
#include "ui/glyph_panel.h"

namespace bn::reader {

class BookShelf;

// One reading session's work on the pages around the one shown. The finder
// owns the layouts. This owns the drawing in progress, its timings and the
// page count that can make a completed drawing stale. See docs/page-preparation.md.
class PagePreparation final {
 public:
  PagePreparation(PageFinder& finder, const layout::FaceSetting& setting, core::Clock& clock, core::TraceStream& stream,
                  core::Storage& storage) noexcept
      : finder_(finder), setting_(setting), clock_(clock), stream_(stream), index_(storage), section_(storage) {}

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
      ahead_ = {};
      drawnAhead_ = DrawnAhead::kDrawing;
    }
    if (drawnAhead_ != DrawnAhead::kDrawing) {
      return FinishDrawing(began, until, pictures, panel, display);
    }
    Drawing drawing = draw(begin);
    while (drawing == Drawing::kMore && clock_.NowUs() < until) {
      drawing = draw(false);
    }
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

  // Load before drawing the first footer. A save holds the same buffer,
  // so a press during a save can defer the lookup until the next idle turn.
  bool NeedsLoad(std::size_t chapter) const noexcept { return !Saving() && count_.Chapter() != chapter; }
  void LoadStep(const BookShelf& shelf, std::size_t chapter, const layout::ChapterPage& page) noexcept;
  void CancelLoad(bool turning = false) noexcept;
  bool Saving() const noexcept { return indexState_ == IndexState::kPending || indexState_ == IndexState::kSaving; }
  void SaveStep() noexcept;
  // A new book or layout must not see the old count, even for the same
  // chapter number. Let an outstanding save finish with the only array.
  void LeaveCount() noexcept;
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
  std::optional<PageCount::Number> NumberOf(std::size_t chapter, layout::ChapterPlace first) const noexcept {
    return retired_ ? std::nullopt : count_.NumberOf(chapter, first);
  }
  std::optional<PageCount::Number> SectionNumber(BookShelf& shelf, std::size_t chapter, const ChapterTitles& titles,
                                                 layout::ChapterPlace first) noexcept {
    return retired_
               ? std::nullopt
               : section_.Number(shelf, chapter, titles.SectionAt(first), count_, first,
                                 location_ && location_->entry.chapter == chapter ? std::optional(location_->entry.key)
                                                                                  : std::nullopt);
  }
  bool RestoreSectionStep(BookShelf& shelf, std::size_t chapter, const ChapterTitles& titles,
                          layout::ChapterPlace first, std::uint64_t budget) noexcept;
  void InterruptSection() noexcept { section_.Interrupt(); }
  void Imported() noexcept { section_.Imported(); }
  bool CanCount(std::size_t chapter, layout::ChapterPlace first, std::uint64_t budget) const noexcept;
  void CountStep(std::size_t chapter, const layout::ChapterPage& page, std::uint64_t until) noexcept;

 private:
  bool FinishDrawing(std::uint64_t began, std::uint64_t until, PagePictures& pictures, ui::GlyphPanel& panel,
                     const core::Display& display) noexcept;
  void Recount(std::size_t chapter) noexcept;
  void SayNotCounted(std::size_t chapter, bool unheld, std::size_t page) noexcept;
  PageFinder& finder_;
  const layout::FaceSetting& setting_;
  core::Clock& clock_;
  core::TraceStream& stream_;
  DrawnAhead drawnAhead_ = DrawnAhead::kNone;
  WorkAhead ahead_;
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
  std::uint64_t restoreUntil_ = 0;
  enum class IndexState : std::uint8_t { kNone, kLoading, kRestored, kPending, kSaving };
  IndexState indexState_ = IndexState::kNone;
  // Time spent on the initial count or the current search for missing
  // starts, and the part of the budget used since the last page was shown.
  std::uint64_t countUs_ = 0;
  std::uint64_t countOnPageUs_ = 0;
};

}  // namespace bn::reader
