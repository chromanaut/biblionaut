#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "reader/book_shelf.h"
#include "reader/shelf_importer.h"
#include "reader/wanted_start.h"

namespace bn::reader {

// An import the reader is waiting for. The viewer responds to requests for
// memory and the bundle file, and chooses the page to show after recovery.
// See docs/foreground-import.md.
class ForegroundImport final {
 public:
  ForegroundImport(BookShelf& shelf, ShelfImporter& importer) noexcept : shelf_(shelf), importer_(importer) {}
  // With `start`, the reader waits only for the start of the chapter, where
  // that is worthwhile (WantedStart).
  void BeginChapter(std::size_t chapter, std::uint64_t now, WantedStart start = {}) noexcept;
  void BeginBundle(std::string_view madeBy, std::uint64_t now) noexcept;
  void TakeOver(std::uint64_t now, const WantedStart& start = {}) noexcept;

  bool Making() const noexcept { return making_; }
  bool Canceled() const noexcept { return outcome_ == Outcome::kCanceled; }
  bool Failed() const noexcept { return outcome_ == Outcome::kFailed; }
  bool WaitingForRoom() const noexcept { return stage_ == Stage::kRoom; }
  void NeedRoom() noexcept { stage_ = Stage::kRoom; }
  void NoteDrawn() noexcept { noteDrawn_ = true; }
  bool NoteDue(std::uint64_t now, std::uint64_t delay) const noexcept {
    return !noteDrawn_ && !Canceled() && stage_ == Stage::kImporting && now - beganUs_ >= delay;
  }

  // The viewer must allocate on kAllocate and close the finder on kLend,
  // then step again. kEnd asks it to call End with the page restoration.
  enum class Work : std::uint8_t { kMore, kAllocate, kLend, kEnd, kReady, kBundleEnded, kUnreadable, kNoMemory };
  [[nodiscard]] Work Step() noexcept;
  // Continue after the viewer retries allocation without the panel buffers.
  [[nodiscard]] Work RoomAvailable(bool allocated) noexcept;
  // Cancellation during a reopen changes the destination but cannot end
  // the importer again or interrupt the shelf's recovery.
  [[nodiscard]] Work Cancel() noexcept;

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
