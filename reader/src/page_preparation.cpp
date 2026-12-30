#include "reader/page_preparation.h"

#include <cstddef>
#include <cstdint>
#include <optional>

#include "books/book_shelf.h"
#include "books/trace_ids.h"
#include "core/log_line.h"
#include "core/storage.h"
#include "core/trace.h"

namespace bn::reader {

PagePreparation::DrawnAhead PagePreparation::Take() noexcept {
  const DrawnAhead drawn = drawnAhead_;
  listStale_ = listStale_ || drawn != DrawnAhead::kNone;
  drawnAhead_ = DrawnAhead::kNone;
  finder_.DrawnAhead(false);
  return drawn;
}

void PagePreparation::PanelFailed() noexcept {
  Discard();
  ahead_.written = false;
}

bool PagePreparation::NeedsDrawing(std::size_t chapter, layout::ChapterPlace first) const noexcept {
  return drawnAhead_ != DrawnAhead::kDone && finder_.AheadSet(chapter, first);
}

bool PagePreparation::DrawReady(const ui::GlyphPanel& panel, const core::Display& display) const noexcept {
  switch (drawnAhead_) {
    case DrawnAhead::kDrawn:
      return !display.Busy();
    case DrawnAhead::kWriting:
      // Its last turn, once the panel has finished, marks it done.
      return panel.WorkWaiting() || !display.Busy();
    case DrawnAhead::kNone:
    case DrawnAhead::kDrawing:
    case DrawnAhead::kPicturing:
    case DrawnAhead::kDone:
      break;
  }
  return drawnAhead_ != DrawnAhead::kDone;
}

bool PagePreparation::FinishDrawing(std::uint64_t began, std::uint64_t until, PagePictures& pictures,
                                    ui::GlyphPanel& panel, const core::Display& display) noexcept {
  switch (drawnAhead_) {
    case DrawnAhead::kPicturing: {
      const bool more = pictures.MakeUntil(until);
      ahead_.madeUs += clock_.NowUs() - began;
      if (!more) {
        // The viewer logs the pictures once it uses the page: until then, it
        // may discard the page.
        drawnAhead_ = DrawnAhead::kDrawn;
      }
      return true;
    }
    case DrawnAhead::kDrawn:
      if (display.Busy()) {
        return true;
      }
      // The panel declines the page where it could not show it correctly by a
      // fast refresh (core::Display::Prepare()).
      ahead_.written = panel.Prepare();
      drawnAhead_ = ahead_.written ? DrawnAhead::kWriting : DrawnAhead::kDone;
      return true;
    case DrawnAhead::kWriting:
      switch (panel.Tick(until, false)) {
        case ui::GlyphPanel::Turn::kFailed:
          return false;
        case ui::GlyphPanel::Turn::kIdle:
        case ui::GlyphPanel::Turn::kShown:
          drawnAhead_ = DrawnAhead::kDone;
          break;
        case ui::GlyphPanel::Turn::kWorking:
        case ui::GlyphPanel::Turn::kWaiting:
          break;
      }
      ahead_.writtenUs += clock_.NowUs() - began;
      return true;
    case DrawnAhead::kNone:
    case DrawnAhead::kDrawing:
    case DrawnAhead::kDone:
      return true;
  }
  return true;
}

void PagePreparation::LeaveCount() noexcept {
  section_.Forget();
  if (Saving()) {
    retired_ = true;
  } else {
    ClearDocument();
  }
}

void PagePreparation::ResetCount() noexcept {
  section_.Forget();
  ClearDocument();
}

void PagePreparation::ClearDocument() noexcept {
  section_.Interrupt();
  trySection_ = false;
  index_.Cancel();
  indexState_ = IndexState::kNone;
  location_.reset();
  retired_ = false;
  count_.Reset();
  countUs_ = 0;
}

void PagePreparation::CancelLoad(bool turning) noexcept {
  if (turning) {
    section_.Pause();
  } else {
    section_.Interrupt();
  }
  // The layout is the same, so the section keeps what it knows of its documents.
  if (indexState_ == IndexState::kLoading) {
    ClearDocument();
  }
}

void PagePreparation::LoadStep(const BookShelf& shelf, std::size_t chapter, const layout::ChapterPage& page) noexcept {
  PageIndexStatus status = PageIndexStatus::kMiss;
  if (indexState_ == IndexState::kLoading && location_ && location_->entry.chapter == chapter) {
    status = index_.Step();
  } else {
    ClearDocument();
    const auto key = finder_.CountKey(chapter);
    if (!key) {
      count_.Begin(chapter);
      return;
    }
    location_ = CountLocation{.epubPath = shelf.EpubPath(),
                              .entry = {.documents = shelf.Bundle().Book().documents,
                                        .chapter = chapter,
                                        .blocks = finder_.End().block,
                                        .key = *key}};
    status = index_.Load(location_->epubPath, location_->entry, count_);
  }
  if (status == PageIndexStatus::kMore) {
    indexState_ = IndexState::kLoading;
    return;
  }
  if (status != PageIndexStatus::kOk) {
    indexState_ = IndexState::kNone;
    if (status == PageIndexStatus::kStoreFailed) {
      core::LogLine line;
      line.Text("book: could not load page count (").Text(core::StorageStatusName(index_.StoreStatus())).Text(")");
      stream_.SendText(line.View());
    }
    count_.Begin(chapter);
    return;
  }
  indexState_ = IndexState::kRestored;
  CheckPage(chapter, page);
  if (indexState_ != IndexState::kRestored) {
    return;
  }
  trySection_ = true;
  restoreUntil_ = 0;
  Remember(chapter, page);
  // A lookup deferred behind the previous chapter's save may finish
  // after we already drew the next page without its number.
  if (AheadHasNumber(chapter, page.next)) {
    Discard();
  }
  core::LogLine line;
  line.Text("book: chapter ").Number(chapter + 1).Text(": restored ").Count(count_.Pages(), " page", " pages");
  stream_.SendText(line.View());
}

bool PagePreparation::RestoreSectionStep(BookShelf& shelf, std::size_t chapter, const ChapterTitles& titles,
                                         const layout::ChapterPage& page, std::uint64_t budget) noexcept {
  if (!trySection_ || !count_.Done() || count_.Chapter() != chapter) {
    return false;
  }
  // All remaining files share one deadline, even across viewer turns.
  // A miss or a gap in a sparse count always waits for idle time.
  if (restoreUntil_ == 0) {
    restoreUntil_ = clock_.NowUs() + budget;
    static_cast<void>(SectionNumber(shelf, chapter, titles, page));
  }
  if (clock_.NowUs() < restoreUntil_ && section_.RestoreStep(finder_)) {
    return true;
  }
  trySection_ = false;
  return false;
}

void PagePreparation::SaveStep() noexcept {
  if (!location_ || !Saving()) {
    return;
  }
  const auto status =
      indexState_ == IndexState::kPending ? index_.Save(location_->epubPath, location_->entry, count_) : index_.Step();
  if (status == PageIndexStatus::kMore) {
    indexState_ = IndexState::kSaving;
    return;
  }
  if (status == PageIndexStatus::kStoreFailed) {
    core::LogLine line;
    line.Text("book: could not save page count (").Text(core::StorageStatusName(index_.StoreStatus())).Text(")");
    stream_.SendText(line.View());
  }
  if (retired_) {
    ResetCount();
  } else {
    indexState_ = IndexState::kNone;
    location_.reset();
  }
}

void PagePreparation::Recount(std::size_t chapter) noexcept {
  section_.Forget();
  // Keep the key for the replacement. Never reload the same bad record
  // while working on this chapter.
  indexState_ = IndexState::kNone;
  count_.Begin(chapter);
  countUs_ = 0;
  Discard();
  core::LogLine line;
  line.Text("book: chapter ").Number(chapter + 1).Text(": page boundaries changed, counting again");
  stream_.SendText(line.View());
}

void PagePreparation::CheckPage(std::size_t chapter, const layout::ChapterPage& page) noexcept {
  if (indexState_ == IndexState::kRestored && count_.Chapter() == chapter && setting_.RunsNotHeld() == 0 &&
      !count_.Fits(page)) {
    Recount(chapter);
  }
}

void PagePreparation::Remember(std::size_t chapter, const layout::ChapterPage& page) noexcept {
  if (!Saving() && count_.Chapter() == chapter && setting_.RunsNotHeld() == 0) {
    count_.Remember(page);
  }
}

std::optional<PageFinder::Goal> PagePreparation::CountedGoal(const PageFinder::Goal& goal, bool left) const noexcept {
  using Entry = PageFinder::Entry;
  if (retired_ || count_.Chapter() != goal.chapter) {
    return std::nullopt;
  }
  std::optional<layout::ChapterPlace> first;
  switch (goal.entry) {
    case Entry::kEnd:
      if (finder_.HasOpen(goal.chapter)) {
        first = count_.StartBefore(finder_.End());
      }
      break;
    case Entry::kUp:
      first = count_.StartBefore(goal.place);
      break;
    case Entry::kAbout:
      // An entry of the contents has a direction. Its page begins with its heading.
      if (goal.direction == 0) {
        first = count_.StartAt(goal.place);
      }
      break;
    case Entry::kDown:
      if (left) {
        first = count_.StartAt(goal.place);
      }
      break;
    case Entry::kStart:
      break;
  }
  if (!first || (goal.entry == Entry::kDown && *first == goal.place)) {
    return std::nullopt;
  }
  return PageFinder::Goal{.chapter = goal.chapter, .entry = Entry::kDown, .place = *first, .direction = goal.direction};
}

PagePreparation::Aligning PagePreparation::AlignStep(const BookShelf& shelf, const PageFinder::Goal& goal, bool left,
                                                     std::uint64_t until) noexcept {
  using Entry = PageFinder::Entry;
  const bool again = goal.entry == Entry::kAbout && goal.direction == 0;
  const bool where = again || (goal.entry == Entry::kDown && left);
  if (aligned_ || finder_.HasStart(goal.chapter) || (!where && goal.entry != Entry::kEnd && goal.entry != Entry::kUp)) {
    return Aligning::kDone;
  }
  if (again && alignBy_ == 0) {
    alignBy_ = clock_.NowUs() + kCountFirstUs;
  }
  const bool waits = again && clock_.NowUs() < alignBy_;
  if (retired_ || count_.Chapter() != goal.chapter) {
    // The count of another chapter or layout may still be on its way to the
    // card, from the memory that this chapter's needs.
    if (Saving()) {
      if (!waits) {
        return Aligning::kDone;
      }
      BN_TRACE_PROFILE_SCOPE(kSpanViewerSaveCount);
      SaveStep();
    } else {
      BN_TRACE_PROFILE_SCOPE(kSpanViewerLoadCount);
      LoadStep(shelf, goal.chapter, {});
    }
    return Aligning::kMore;
  }
  // Once the count knows the page, it goes on for the total, so that the page
  // can show its number.
  const bool found = count_.StartAt(goal.place).has_value();
  const auto next = waits && !(found && count_.Done()) ? count_.Next(goal.place) : std::nullopt;
  if (next && WorthWaiting(next->first, found ? finder_.End() : goal.place)) {
    BN_TRACE_PROFILE_SCOPE(kSpanViewerCount);
    layout::ChapterPage upTo;
    upTo.next = goal.place;
    CountStep(goal.chapter, upTo, until);
    countedFirst_ = true;
    return Aligning::kMore;
  }
  const auto counted = CountedGoal(goal, left);
  if (!counted && !countedFirst_) {
    return Aligning::kDone;
  }
  if (counted && where) {
    kept_ = {.chapter = goal.chapter, .place = goal.place};
  }
  aligned_ = true;
  if (countedFirst_) {
    // The first footer can have its number, as after a load.
    trySection_ = count_.Done();
    restoreUntil_ = 0;
  }
  finder_.Go(counted ? *counted : goal);
  return Aligning::kRedirected;
}

bool PagePreparation::WorthWaiting(layout::ChapterPlace reached, layout::ChapterPlace wanted) const noexcept {
  const std::uint64_t spent = clock_.NowUs() + kCountFirstUs - alignBy_;
  return spent < kJudgeCountUs || spent * wanted.block <= kCountFirstUs * reached.block;
}

layout::ChapterPlace PagePreparation::LineToKeep(std::size_t chapter, const layout::ChapterPage& page) const noexcept {
  const bool holds = kept_ && kept_->chapter == chapter && kept_->place >= page.first && kept_->place < page.next;
  return holds ? kept_->place : page.first;
}

layout::ChapterPlace PagePreparation::CountTo(std::size_t chapter, layout::ChapterPlace next) const noexcept {
  return AheadInChapter(chapter, next) ? finder_.AheadPage().next : next;
}

bool PagePreparation::AheadHasNumber(std::size_t chapter, layout::ChapterPlace next) const noexcept {
  return drawnAhead_ != DrawnAhead::kNone && AheadInChapter(chapter, next) &&
         count_.NumberOf(chapter, finder_.AheadPage()).has_value();
}

bool PagePreparation::CanCount(std::size_t chapter, layout::ChapterPlace next, std::uint64_t budget) const noexcept {
  return !Saving() && countOnPageUs_ < budget &&
         (count_.Chapter() != chapter || count_.Next(CountTo(chapter, next)) ||
          (count_.Done() && !count_.Paused() && section_.Pending(chapter))) &&
         finder_.CanCount(chapter);
}

void PagePreparation::CountStep(std::size_t chapter, const layout::ChapterPage& page, std::uint64_t until) noexcept {
  const std::uint64_t began = clock_.NowUs();
  if (count_.Chapter() != chapter) {
    ClearDocument();
    count_.Begin(chapter);
  }
  const layout::ChapterPlace target = CountTo(chapter, page.next);
  const std::optional<PageCount::Page> next = count_.Next(target);
  if (!next) {
    if (count_.Done() && section_.Pending(chapter)) {
      section_.Step(finder_, count_, until);
      countOnPageUs_ += clock_.NowUs() - began;
      if (section_.Ready() && AheadHasNumber(chapter, page.next)) {
        Discard();
      }
    }
    return;
  }
  const bool counting = !count_.Done();
  const bool afterHadNumber = AheadHasNumber(chapter, page.next);
  // The count releases no face, so it holds every face that the chapter uses,
  // where a page that Down shows begins with at most kKeptFaces held. Where the
  // image cannot hold one more, the setting lays a run out in another face, and
  // the lines may break where they do not on the page shown. The viewer
  // cannot use that layout to count or to fill a gap.
  const std::uint32_t notHeld = setting_.RunsNotHeld();
  const PageFinder::Counted counted = finder_.CountStep(next->first, until);
  const std::uint64_t elapsed = clock_.NowUs() - began;
  countOnPageUs_ += elapsed;
  countUs_ += elapsed;
  const bool unheld = setting_.RunsNotHeld() != notHeld;
  if (unheld || counted == PageFinder::Counted::kFailed) {
    count_.LayoutFailed();
  } else if (counted == PageFinder::Counted::kMore) {
    return;
  } else {
    count_.Add(target, finder_.CountedPage(), finder_.End());
    if (notHeld == 0) {
      count_.Remember(page);
    }
  }
  if (count_.Paused()) {
    core::LogLine line;
    line.Text("book: chapter ")
        .Number(chapter + 1)
        .Text(": paused finding nearby page numbers at page ")
        .Number(next->number);
    stream_.SendText(line.View());
    countUs_ = 0;
    return;
  }
  if (!count_.Done()) {
    if (indexState_ == IndexState::kRestored) {
      Recount(chapter);
      return;
    }
    if (afterHadNumber) {
      // The replay contradicted the count. Drop the drawing with its old number.
      Discard();
    }
    if (!count_.Next(target)) {
      SayNotCounted(chapter, unheld, next->number);
      if (count_.TooLong()) {
        section_.TooLong(chapter);
      }
    }
    return;
  }
  if (counting) {
    if (location_) {
      indexState_ = IndexState::kPending;
    }
    core::LogLine line;
    line.Text("book: chapter ").Number(chapter + 1).Text(": ").Count(count_.Pages(), " page", " pages");
    line.Text(", counted in ").Number(countUs_ / 1000).Text(" ms");
    stream_.SendText(line.View());
    countUs_ = 0;
  } else if (!count_.Next(target)) {
    core::LogLine line;
    line.Text("book: chapter ")
        .Number(chapter + 1)
        .Text(": found nearby page numbers in ")
        .Number(countUs_)
        .Text(" us");
    stream_.SendText(line.View());
    countUs_ = 0;
  }
  // The current page stays on the panel. Only the drawing prepared for
  // the next press needs replacing when its number becomes available.
  if (!afterHadNumber && AheadHasNumber(chapter, page.next)) {
    Discard();
  }
}

void PagePreparation::SayNotCounted(std::size_t chapter, bool unheld, std::size_t page) noexcept {
  core::LogLine line;
  line.Text("book: chapter ").Number(chapter + 1).Text(": its pages are not counted, since ");
  if (count_.TooLong()) {
    line.Text("it is too long");
  } else if (unheld) {
    line.Text("the fonts image could not hold all of its faces at once");
  } else {
    line.Text("the viewer could not lay out page ").Number(page);
  }
  stream_.SendText(line.View());
}

}  // namespace bn::reader
