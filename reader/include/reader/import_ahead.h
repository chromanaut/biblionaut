#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "core/clock.h"
#include "core/trace_stream.h"
#include "reader/book_shelf.h"
#include "reader/import_ahead_chooser.h"
#include "reader/shelf_importer.h"

namespace bn::reader {

// A run of chapter imports while the reader reads. The viewer and the run
// share one importer. The viewer owns the pages and lends their memory when
// Step requests it. See docs/import-ahead.md.
class ImportAhead final {
 public:
  using Reach = ImportAheadChooser::Reach;
  ImportAhead(BookShelf& shelf, ShelfImporter& importer, core::Clock& clock, core::TraceStream& stream,
              Reach reach) noexcept
      : shelf_(shelf), importer_(importer), clock_(clock), stream_(stream), chooser_(reach) {}
  ImportAhead(const ImportAhead&) = delete;
  ImportAhead& operator=(const ImportAhead&) = delete;
  ~ImportAhead() = default;

  void SetReach(Reach reach) noexcept { chooser_.SetReach(reach); }
  void BookOpened() noexcept { chooser_.BookOpened(); }
  void Failed() noexcept { chooser_.Failed(importer_.Chapter(), importer_.Why()); }
  bool MayRun(std::size_t chapter) const noexcept;
  bool From(std::size_t chapter) const noexcept { return chooser_.From() == chapter; }
  bool InChapter() const noexcept { return state_ == State::kImporting || state_ == State::kPaused; }
  // Whether the run is for the rest of `chapter`, the chapter shown: it is
  // importing all of that chapter, of which only the start was imported, or has
  // just done so. Such a run ends after the chapter.
  bool ForRestOf(std::size_t chapter) const noexcept {
    return Active() && restOfShown_ && importer_.Chapter() == chapter;
  }
  bool Active() const noexcept { return InChapter() || state_ == State::kBetweenChapters; }
  bool HoldsBundle() const noexcept;
  bool Reseating() const noexcept { return state_ == State::kReseating; }
  std::size_t Imported() const noexcept { return imported_; }
  std::size_t Abandoned() const noexcept { return abandoned_; }

  // The viewer can give a turn to other work after kMore. On kAllocate it
  // must allocate the importer, on kEnd it must end the run. After reopening
  // the bundle it must reconnect the finder or report the failure.
  enum class Work : std::uint8_t { kMore, kAllocate, kEnd, kReopened, kUnreadable, kReseat };
  Work Step(std::size_t chapter, bool showedKeptPage, std::uint64_t until) noexcept;

  // The viewer translates the press into a destination. With the page
  // memory on loan it can still show a page from the panel's spare plane.
  // kNextPage is the page after the one shown, in the same chapter: while the
  // run imports the chapter shown, that page waits for the chapter.
  enum class Destination : std::uint8_t { kKeptPage, kNextPage, kNextChapter, kOther };
  enum class Response : std::uint8_t { kPass, kWait, kShowKept, kContinue, kRelease };
  Response Press(std::size_t chapter, Destination destination, bool memoryOut) noexcept;
  void CancelSearch() noexcept;
  void Reseat() noexcept { state_ = State::kReseating; }
  // The foreground takes over the importer or will open the bundle itself.
  void HandOver() noexcept { state_ = State::kNone; }

  // Free the importer before restoring the pages. Reopening a bundle can
  // allocate memory too, so the pages have to come first.
  using Finish = ShelfImporter::Finish;
  template <typename Restore>
  [[nodiscard]] Finish End(bool abandon, Restore restore) noexcept {
    if (abandon && InChapter()) {
      ++abandoned_;
    }
    const Finish result = importer_.EndAndRestore(restore);
    state_ = result == Finish::kReopen ? State::kReopening : State::kNone;
    return result;
  }
  [[nodiscard]] std::string_view Reopen() noexcept;

 private:
  enum class State : std::uint8_t { kNone, kChecking, kImporting, kPaused, kBetweenChapters, kReopening, kReseating };
  Work Search(std::size_t chapter, bool showedKeptPage, std::uint64_t until) noexcept;
  Work Import(std::uint64_t until) noexcept;

  BookShelf& shelf_;
  ShelfImporter& importer_;
  core::Clock& clock_;
  core::TraceStream& stream_;
  ImportAheadChooser chooser_;
  State state_ = State::kNone;
  bool restOfShown_ = false;  // The chapter chosen last was the chapter shown (ForRestOf()).
  std::size_t imported_ = 0;
  std::size_t abandoned_ = 0;
};

}  // namespace bn::reader
