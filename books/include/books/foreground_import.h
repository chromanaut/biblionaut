#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "books/book_shelf.h"
#include "books/shelf_importer.h"
#include "books/wanted_start.h"

namespace bn::reader {

// Runs an import for which the reader is waiting, of a chapter or of a new
// bundle (docs/foreground-import.md). Begin it, or take over an import ahead,
// and then call Step() and do what each result requires until the result is
// kReady, kBundleEnded, kUnreadable, or kNoMemory. Used by one task.
class ForegroundImport final {
 public:
  ForegroundImport(BookShelf& shelf, ShelfImporter& importer) noexcept : shelf_(shelf), importer_(importer) {}
  // BeginChapter() begins importing chapter `chapter`, or only its start
  // (ShelfImporter::BeginChapter()). BeginBundle() begins making the bundle of
  // the book that the shelf could not open. TakeOver() continues the import of
  // a chapter that ImportAhead began, and calls ShelfImporter::StopAfter().
  // `now` is when the reader began to wait.
  void BeginChapter(std::size_t chapter, std::uint64_t now, WantedStart start = {}) noexcept;
  void BeginBundle(std::string_view madeBy, std::uint64_t now) noexcept;
  void TakeOver(std::uint64_t now, const WantedStart& start = {}) noexcept;

  // Return whether the import makes a bundle, whether the viewer canceled it,
  // and whether it failed.
  bool Making() const noexcept { return making_; }
  bool Canceled() const noexcept { return outcome_ == Outcome::kCanceled; }
  bool Failed() const noexcept { return outcome_ == Outcome::kFailed; }
  // Call NeedRoom() if the importer does not fit in the free memory. Step() then
  // does nothing until RoomAvailable().
  bool WaitingForRoom() const noexcept { return stage_ == Stage::kRoom; }
  void NeedRoom() noexcept { stage_ = Stage::kRoom; }
  // NoteDue() returns whether the reader has waited for `delay` microseconds
  // without a note. Call NoteDrawn() after drawing one.
  void NoteDrawn() noexcept { noteDrawn_ = true; }
  bool NoteDue(std::uint64_t now, std::uint64_t delay) const noexcept {
    return !noteDrawn_ && !Canceled() && stage_ == Stage::kImporting && now - beganUs_ >= delay;
  }

  // The result of a call, and what the caller must do:
  //
  //   kMore         call Step() again
  //   kAllocate     allocate the importer, and then call Step(), or NeedRoom()
  //                 if that fails
  //   kLend         stop all other reads of the bundle, and then call Step()
  //   kEnd          call End()
  //   kReady        nothing: the import has ended, and the bundle is open
  //   kBundleEnded  nothing: the making of a bundle has ended
  //   kUnreadable   nothing: the shelf could not open the bundle again, for the
  //                 reason that WhyUnreadable() returns
  //   kNoMemory     nothing: the memory of the pages could not be allocated
  enum class Work : std::uint8_t { kMore, kAllocate, kLend, kEnd, kReady, kBundleEnded, kUnreadable, kNoMemory };
  [[nodiscard]] Work Step() noexcept;
  // Call this after NeedRoom(), when you have tried to allocate the importer
  // again. If `allocated` is false, the import fails.
  [[nodiscard]] Work RoomAvailable(bool allocated) noexcept;
  // Cancels the import. If the shelf is opening the bundle again, returns kMore,
  // because the shelf has to finish first.
  [[nodiscard]] Work Cancel() noexcept;

  // Frees the importer, and then calls `restore`, which allocates the memory of
  // the pages again and returns false if it cannot
  // (ShelfImporter::EndAndRestore()).
  template <typename Restore>
  [[nodiscard]] Work End(Restore restore) noexcept {
    const auto result = importer_.EndAndRestore(restore);
    if (result == ShelfImporter::Finish::kNoMemory) {
      return Work::kNoMemory;
    }
    if (making_) {
      making_ = false;
      return Work::kBundleEnded;
    }
    if (result == ShelfImporter::Finish::kReady) {
      return Work::kReady;
    }
    return BeginReopen();
  }
  // Returns the reason for kUnreadable.
  std::string_view WhyUnreadable() const noexcept { return why_; }

 private:
  void Reset(std::uint64_t now) noexcept;
  enum class Stage : std::uint8_t { kImporting, kRoom, kReopening };
  enum class Outcome : std::uint8_t { kNormal, kFailed, kCanceled };
  Work BeginReopen() noexcept;

  BookShelf& shelf_;
  ShelfImporter& importer_;
  Stage stage_ = Stage::kImporting;
  Outcome outcome_ = Outcome::kNormal;
  std::uint64_t beganUs_ = 0;
  bool making_ = false;
  bool noteDrawn_ = false;
  std::string_view why_;
};

}  // namespace bn::reader
