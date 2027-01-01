#include "books/import_ahead_chooser.h"

#include <algorithm>
#include <span>

namespace bn::reader {

void ImportAheadChooser::BookOpened() noexcept {
  failedCount_ = 0;
  stopped_ = false;
  finishedFrom_.reset();
}

void ImportAheadChooser::Begin(std::size_t chapter, std::size_t chapters) noexcept {
  from_ = chapter;
  chapters_ = chapters;
  away_ = 0;
  before_ = false;
  downTo_.reset();
}

std::optional<std::size_t> ImportAheadChooser::Next() noexcept {
  if (!MayImport()) {
    return std::nullopt;
  }
  if (!before_ && from_ + away_ >= chapters_) {
    if (reach_ != Reach::kRestOfBook) {
      return std::nullopt;
    }
    before_ = true;
    away_ = 1;
  }
  if (!before_) {
    return from_ + away_;
  }
  if (away_ > from_) {
    return std::nullopt;
  }
  return from_ - away_;
}

ImportAheadChooser::Finding ImportAheadChooser::Add(PageFinder::Holds holds) noexcept {
  const std::size_t chapter = before_ ? from_ - away_ : from_ + away_;
  if (!before_ && away_ != 0 && !downTo_ && holds != PageFinder::Holds::kNothing) {
    downTo_ = chapter;
  }
  if (holds == PageFinder::Holds::kNotImported && !HasFailed(chapter)) {
    return Finding::kImport;
  }
  if (reach_ == Reach::kNextChapter && downTo_) {
    return Finding::kNothing;
  }
  ++away_;
  return Finding::kGoOn;
}

void ImportAheadChooser::Failed(std::size_t chapter, ShelfImporter::NotImported why) noexcept {
  if (HasFailed(chapter)) {
    return;
  }
  // Each of these reasons applies to every chapter of the book.
  if (why == ShelfImporter::NotImported::kNoEpub || why == ShelfImporter::NotImported::kNoMemory ||
      why == ShelfImporter::NotImported::kCardFull || why == ShelfImporter::NotImported::kTooLarge ||
      why == ShelfImporter::NotImported::kOtherRules || failedCount_ == kMostFailed) {
    stopped_ = true;
    return;
  }
  failed_[failedCount_++] = chapter;
}

bool ImportAheadChooser::HasFailed(std::size_t chapter) const noexcept {
  const std::span<const std::size_t> failed = std::span(failed_).first(failedCount_);
  return std::ranges::find(failed, chapter) != failed.end();
}

}  // namespace bn::reader
