#include "books/import_ahead.h"

#include <cstddef>
#include <string_view>

#include "books/import_ahead_chooser.h"
#include "books/page_finder.h"
#include "books/shelf_importer.h"
#include "core/log_line.h"
#include "core/work_slice.h"
#include "epub/bundle.h"

namespace bn::reader {

bool ImportAhead::MayRun(const Shown& shown) const noexcept {
  // With PSRAM, the import of a chapter that the run has begun never waits. A
  // press that ends the run discards that import even while it is paused.
  return chooser_.MayImport() && shelf_.Bundle().IsOpen() &&
         (Active() || (!chooser_.FinishedFrom(shown.chapter) && shelf_.Bundle().Totals().notImported != 0)) &&
         (shown.rested || NeededNext(shown) || (shown.keepsPages && InChapter()) || !chooser_.NeedsRest(shown));
}

bool ImportAhead::NeededNext(const Shown& shown) const noexcept {
  // While the importer has the memory for pages, the page finder cannot report
  // the missing chapter, so compare the chapter with the one that the run chose.
  return ForRestOf(shown.chapter) || (Active() && shown.missing == importer_.Chapter()) ||
         (!shown.keepsPages && shown.endsChapter && ForNextOf(shown.chapter));
}

bool ImportAhead::HoldsBundle() const noexcept {
  return state_ == State::kReopening || (InChapter() && importer_.Committing());
}

ImportAhead::Work ImportAhead::Step(const Shown& shown, bool showedKeptPage, const core::Deadline& deadline) noexcept {
  switch (state_) {
    case State::kNone:
    case State::kChecking:
    case State::kBetweenChapters:
      return Search(shown, showedKeptPage, deadline);
    case State::kPaused:
    case State::kImporting:
      return Import(deadline);
    case State::kReopening:
      if (core::RunSlice(deadline, true, [this] { return shelf_.OpenStep(); })) {
        return Work::kMore;
      }
      state_ = State::kNone;
      return shelf_.Opened() ? Work::kReopened : Work::kUnreadable;
    case State::kReseating:
      return Work::kReseat;
  }
  return Work::kMore;
}

ImportAhead::Work ImportAhead::Search(const Shown& shown, bool showedKeptPage,
                                      const core::Deadline& deadline) noexcept {
  // Return memory to the viewer when it shows its last prepared page, or when
  // the page finder can now lay out text that the next press needs.
  if (state_ == State::kBetweenChapters && (showedKeptPage || NeededNext(shown))) {
    return Work::kEnd;
  }
  if (state_ == State::kNone || !From(shown.chapter)) {
    if (state_ == State::kNone) {
      state_ = State::kChecking;
    }
    chooser_.Begin(shown, shelf_.Bundle().Book().documents);
  }
  using Finding = ImportAheadChooser::Finding;
  std::size_t chosen = 0;
  const auto finding = core::RunSlice(deadline, Finding::kGoOn, [this, &chosen] {
    const auto next = chooser_.Next();
    if (!next) {
      return Finding::kNothing;
    }
    chosen = *next;
    const auto record = shelf_.Bundle().ReadChapter(chosen);
    return record ? chooser_.Add(PageFinder::HoldsOf(*record)) : Finding::kNothing;
  });
  if (finding == Finding::kGoOn) {
    return Work::kMore;
  }
  if (finding == Finding::kImport) {
    if (!shown.rested && chooser_.NeedsRest(shown)) {
      return Work::kMore;
    }
    restOfShown_ = chosen == shown.chapter;
    core::LogLine line;
    line.Text("book: chapter ").Number(chosen + 1).Text(" has not been imported: the viewer imports it ahead");
    stream_.SendText(line.View());
    if (!Active()) {
      state_ = State::kImporting;
      importer_.BeginChapter(chosen, clock_.NowUs());
      return Work::kAllocate;
    }
    if (!importer_.ImportNext(chosen, clock_.NowUs())) {
      return Work::kEnd;
    }
    state_ = State::kImporting;
    return Work::kMore;
  }
  chooser_.Finish();
  if (Active()) {
    return Work::kEnd;
  }
  state_ = State::kNone;
  return Work::kMore;
}

ImportAhead::Work ImportAhead::Import(const core::Deadline& deadline) noexcept {
  state_ = State::kImporting;
  using Result = ShelfImporter::Result;
  Result result = Result::kWorking;
  (void)core::RunSlice(deadline, true, [this, &result, &deadline] {
    result = importer_.Step(&deadline);
    if (result == Result::kLending) {
      // The shelf lends its file to the importer in the next step. The page
      // finder can still read the bundle through that file, so go on at once.
      result = importer_.Step(&deadline);
    }
    return result == Result::kWorking && !importer_.WaitingForJob();
  });
  if (result == Result::kDone) {
    ++imported_;
    state_ = State::kBetweenChapters;
    return Work::kImported;
  }
  if (result == Result::kFailed) {
    Failed();
    return Work::kEnd;
  }
  return Work::kMore;
}

void ImportAhead::CancelSearch() noexcept {
  if (state_ == State::kChecking || Reseating()) {
    state_ = State::kNone;
  }
}

ImportAhead::Response ImportAhead::Press(std::size_t chapter, Destination destination, bool memoryOut) noexcept {
  if (HoldsBundle()) {
    return Response::kWait;
  }
  CancelSearch();
  if (!Active()) {
    return Response::kPass;
  }
  core::LogLine line;
  if (!memoryOut) {
    if (state_ == State::kImporting) {
      state_ = State::kPaused;
      line.Text("book: chapter ").Number(importer_.Chapter() + 1).Text(": a press pauses its import ahead");
      stream_.SendText(line.View());
    }
    return Response::kPass;
  }
  if (destination == Destination::kKeptPage) {
    if (state_ == State::kImporting) {
      state_ = State::kPaused;
    }
    return Response::kShowKept;
  }
  const bool next = destination == Destination::kNextChapter && InChapter() && ForNextOf(chapter);
  if (next || (destination == Destination::kNextPage && InChapter() && ForRestOf(chapter))) {
    return Response::kContinue;
  }
  if (InChapter()) {
    line.Text("book: chapter ").Number(importer_.Chapter() + 1).Text(": a press abandons its import ahead");
  } else {
    line.Text("book: a press ends the import ahead between two chapters");
  }
  stream_.SendText(line.View());
  return Response::kRelease;
}

std::string_view ImportAhead::Reopen() noexcept {
  const std::string_view why = shelf_.BeginReopen();
  if (!why.empty()) {
    state_ = State::kNone;
  }
  return why;
}

}  // namespace bn::reader
