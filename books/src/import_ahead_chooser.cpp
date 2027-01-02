#include "books/import_ahead_chooser.h"

#include <algorithm>
#include <span>

namespace bn::reader {

void ImportAheadChooser::BookOpened() noexcept {
  failedCount_ = 0;
  stopped_ = false;
  finishedFrom_.reset();
}

bool ImportAheadChooser::NeedsRest(const Shown& shown) const noexcept {
  // The chooser chooses the chapter that Down needs first, and Down goes on with
  // its import. But if that import has failed, the chooser skips the chapter,
  // and Down needs the importer to try again.
  if (const std::optional<std::size_t> needed = shown.startOnly ? shown.chapter : shown.missing) {
    return HasFailed(*needed);
  }
  if (!shown.keepsPages) {
    return true;
  }
  // A press now ends the import only if it leads to another chapter that is not
  // imported. For Down, this is a chapter that failed. For Up, it is any
  // chapter until the search turns back, and after that one that failed.
  return from_ == shown.chapter && (downFailed_ || (upMissing_ && (!before_ || HasFailed(up_))));
}

void ImportAheadChooser::Begin(const Shown& shown, std::size_t chapters) noexcept {
  from_ = shown.chapter;
  chapters_ = chapters;
  away_ = 0;
  before_ = false;
  downTo_.reset();
  downFailed_ = false;
  findUp_ = shown.keepsPages && from_ != 0;
  up_ = from_;
  upMissing_ = false;
}

std::optional<std::size_t> ImportAheadChooser::Next() noexcept {
  if (!MayImport()) {
    return std::nullopt;
  }
  if (findUp_) {
    return up_ - 1;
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
  if (findUp_) {
    --up_;
    upMissing_ = holds == PageFinder::Holds::kNotImported;
    findUp_ = holds == PageFinder::Holds::kNothing && up_ != 0;
    return Finding::kGoOn;
  }
  const std::size_t chapter = before_ ? from_ - away_ : from_ + away_;
  const bool missing = holds == PageFinder::Holds::kNotImported;
  if (!before_ && away_ != 0 && !downTo_ && holds != PageFinder::Holds::kNothing) {
    downTo_ = chapter;
    downFailed_ = missing && HasFailed(chapter);
  }
  if (missing && !HasFailed(chapter)) {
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
