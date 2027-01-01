#include "books/foreground_import.h"

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

#include "books/wanted_start.h"
#include "epub/bundle.h"

namespace bn::reader {

void ForegroundImport::TakeOver(std::uint64_t now, const WantedStart& start) noexcept {
  Reset(now);
  importer_.StopAfter(start);
}

void ForegroundImport::Reset(std::uint64_t now) noexcept {
  beganUs_ = now;
  stage_ = Stage::kImporting;
  outcome_ = Outcome::kNormal;
  making_ = false;
  noteDrawn_ = false;
  why_ = {};
}

void ForegroundImport::BeginChapter(std::size_t chapter, std::uint64_t now, WantedStart start) noexcept {
  Reset(now);
  importer_.BeginChapter(chapter, now, std::move(start));
}

void ForegroundImport::BeginBundle(std::string_view madeBy, std::uint64_t now) noexcept {
  Reset(now);
  making_ = true;
  importer_.BeginBundle(madeBy, now);
}

ForegroundImport::Work ForegroundImport::Cancel() noexcept {
  outcome_ = Outcome::kCanceled;
  return stage_ == Stage::kReopening ? Work::kMore : Work::kEnd;
}

ForegroundImport::Work ForegroundImport::BeginReopen() noexcept {
  why_ = shelf_.BeginReopen();
  if (!why_.empty()) {
    return Work::kUnreadable;
  }
  stage_ = Stage::kReopening;
  return Work::kMore;
}

ForegroundImport::Work ForegroundImport::RoomAvailable(bool allocated) noexcept {
  if (!allocated) {
    importer_.Fail(ShelfImporter::NotImported::kNoMemory);
    outcome_ = Outcome::kFailed;
    return Work::kEnd;
  }
  stage_ = Stage::kImporting;
  // For a new bundle, the shelf importer has already found the EPUB. Open it in
  // this call.
  return making_ ? Step() : Work::kMore;
}

ForegroundImport::Work ForegroundImport::Step() noexcept {
  if (stage_ == Stage::kReopening) {
    if (shelf_.OpenStep()) {
      return Work::kMore;
    }
    if (!shelf_.Opened()) {
      why_ = epub::BundleStatusName(shelf_.Bundle().Status());
      return Work::kUnreadable;
    }
    return Work::kReady;
  }
  if (WaitingForRoom()) {
    return Work::kMore;
  }
  switch (importer_.Step()) {
    case ShelfImporter::Result::kWorking:
      return Work::kMore;
    case ShelfImporter::Result::kNeedsImporter:
      return Work::kAllocate;
    case ShelfImporter::Result::kLending:
      return Work::kLend;
    case ShelfImporter::Result::kFailed:
      outcome_ = Outcome::kFailed;
      return Work::kEnd;
    case ShelfImporter::Result::kDone:
      return Work::kEnd;
  }
  return Work::kMore;
}

}  // namespace bn::reader
