#include "books/import_ahead.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <string_view>

#include "books/import_ahead_chooser.h"
#include "books/page_finder.h"
#include "books/shelf_importer.h"
#include "core/log_line.h"
#include "core/work_slice.h"
#include "epub/bundle.h"

namespace bn::reader {

bool ImportAhead::MayRun(std::size_t chapter) const noexcept {
  return chooser_.MayImport() && shelf_.Bundle().IsOpen() &&
         (Active() || (!chooser_.FinishedFrom(chapter) && shelf_.Bundle().Totals().notImported != 0));
}

bool ImportAhead::HoldsBundle() const noexcept {
  return state_ == State::kReopening || (InChapter() && importer_.Committing());
}

ImportAhead::Work ImportAhead::Step(std::size_t chapter, bool showedKeptPage, std::uint64_t until) noexcept {
  switch (state_) {
    case State::kNone:
    case State::kChecking:
    case State::kBetweenChapters:
      return Search(chapter, showedKeptPage, until);
    case State::kPaused:
    case State::kImporting:
      return Import(until);
    case State::kReopening:
      if (core::RunSlice({clock_, until}, true, [this] { return shelf_.OpenStep(); })) {
        return Work::kMore;
      }
      state_ = State::kNone;
      return shelf_.Opened() ? Work::kReopened : Work::kUnreadable;
    case State::kReseating:
      return Work::kReseat;
  }
  return Work::kMore;
}

ImportAhead::Work ImportAhead::Search(std::size_t chapter, bool showedKeptPage, std::uint64_t until) noexcept {
  if (state_ == State::kNone || !From(chapter)) {
    if (state_ == State::kNone) {
      state_ = State::kChecking;
    }
    chooser_.Begin(chapter, shelf_.Bundle().Book().documents);
  }
  while (const auto next = chooser_.Next()) {
    const std::expected<epub::BundleChapter, epub::BundleStatus> record = shelf_.Bundle().ReadChapter(*next);
    if (!record) {
      break;
    }
    const auto finding = chooser_.Add(PageFinder::HoldsOf(*record));
    if (finding == ImportAheadChooser::Finding::kImport) {
      // End the run if the viewer has pages to prepare first: after it has
      // shown the kept page, the only one that it had ready, and after the run
      // has imported the rest of the chapter shown, of which the page finder
      // still has only the start open.
      if (showedKeptPage || ForRestOf(chapter)) {
        return Work::kEnd;
      }
      restOfShown_ = *next == chapter;
      core::LogLine line;
      line.Text("book: chapter ").Number(*next + 1).Text(" has not been imported: the viewer imports it ahead");
      stream_.SendText(line.View());
      if (!Active()) {
        state_ = State::kImporting;
        importer_.BeginChapter(*next, clock_.NowUs());
        return Work::kAllocate;
      }
      if (!importer_.ImportNext(*next, clock_.NowUs())) {
        return Work::kEnd;
      }
      state_ = State::kImporting;
      return Work::kMore;
    }
    if (finding == ImportAheadChooser::Finding::kNothing) {
      break;
    }
    if (clock_.NowUs() >= until) {
      return Work::kMore;
    }
  }
  chooser_.Finish();
  if (Active()) {
    return Work::kEnd;
  }
  state_ = State::kNone;
  return Work::kMore;
}

ImportAhead::Work ImportAhead::Import(std::uint64_t until) noexcept {
  state_ = State::kImporting;
  using Result = ShelfImporter::Result;
  Result result = Result::kWorking;
  const core::Deadline deadline{clock_, until};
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
  } else if (result == Result::kFailed) {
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
  const bool next = destination == Destination::kNextChapter && InChapter() && From(chapter) &&
                    chooser_.DownTo() == importer_.Chapter();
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
