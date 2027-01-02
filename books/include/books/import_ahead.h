#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "books/book_shelf.h"
#include "books/import_ahead_chooser.h"
#include "books/shelf_importer.h"
#include "core/clock.h"
#include "core/trace_stream.h"
#include "core/work_slice.h"

namespace bn::reader {

// Imports the other chapters of a book while the reader reads a page, so that
// the reader does not have to wait for them later. docs/import-ahead.md
// explains the design.
//
// While the reader stays on a page, the book viewer calls Step(), and does what
// it returns. Before the viewer handles a press, it calls Press(), and does
// what that returns. To stop for another reason, such as sleep, the viewer
// calls End() if a run is active, and otherwise CancelSearch().
//
// A run lasts from Work::kAllocate to End() or HandOver(). On a device without
// PSRAM, the importer has the memory of the viewer's pages during a run.
//
// Used by one task.
class ImportAhead final {
 public:
  // How far to look for chapters to import, from the chapter shown.
  using Reach = ImportAheadChooser::Reach;
  using Shown = ImportAheadChooser::Shown;
  // The viewer also uses `importer` for the imports that the reader waits for.
  // All of these must outlast this object.
  ImportAhead(BookShelf& shelf, ShelfImporter& importer, core::Clock& clock, core::TraceStream& stream,
              Reach reach) noexcept
      : shelf_(shelf), importer_(importer), clock_(clock), stream_(stream), chooser_(reach) {}
  ImportAhead(const ImportAhead&) = delete;
  ImportAhead& operator=(const ImportAhead&) = delete;
  ~ImportAhead() = default;

  void SetReach(Reach reach) noexcept { chooser_.SetReach(reach); }
  // Call this when the viewer opens a book. ImportAhead forgets what it
  // recorded about the book before, such as the chapters that could not be
  // imported.
  void BookOpened() noexcept { chooser_.BookOpened(); }
  // Records that the importer could not import its current chapter
  // (ShelfImporter::Why()). ImportAhead does not choose that chapter again, or
  // any other if the reason applies to the whole book or too many chapters have
  // failed. Step() calls this if an import fails in a run. The viewer calls it
  // if the importer does not fit in memory, or if an import fails for which the
  // reader is waiting.
  void Failed() noexcept { chooser_.Failed(importer_.Chapter(), importer_.Why()); }
  // Whether there may be a chapter to import now, while the viewer shows the
  // page `shown`. Call Step() only while this, HoldsBundle(), or Reseating() is
  // true.
  bool MayRun(const Shown& shown) const noexcept;
  // Whether the last search for a chapter to import began at `chapter`.
  bool From(std::size_t chapter) const noexcept { return chooser_.From() == chapter; }
  // Whether the importer has begun a chapter of the run and not finished it.
  bool InChapter() const noexcept { return state_ == State::kImporting || state_ == State::kPaused; }
  // Whether the run is importing the rest of `chapter`, the chapter shown, or
  // has just imported it. The run ends after that chapter.
  bool ForRestOf(std::size_t chapter) const noexcept {
    return Active() && restOfShown_ && importer_.Chapter() == chapter;
  }
  // Whether the run is importing the chapter that Down reaches from `chapter`,
  // or has just imported it. False if the run began its search at another
  // chapter.
  bool ForNextOf(std::size_t chapter) const noexcept {
    return Active() && From(chapter) && chooser_.DownTo() == importer_.Chapter();
  }
  // Whether a run has begun and not ended.
  bool Active() const noexcept { return InChapter() || state_ == State::kBetweenChapters; }
  // Whether nothing else may read the bundle now: the importer is committing a
  // chapter, or the shelf is opening the bundle again.
  bool HoldsBundle() const noexcept;
  bool Reseating() const noexcept { return state_ == State::kReseating; }
  // How many chapters the runs have imported, and how many they have abandoned.
  // A chapter that HandOver() leaves to the viewer counts as neither.
  std::size_t Imported() const noexcept { return imported_; }
  std::size_t Abandoned() const noexcept { return abandoned_; }

  // The action that Step() requires of the viewer.
  enum class Work : std::uint8_t {
    kMore,  // Nothing.
    // Pass the bundle to the page finder (PageFinder::Book()), which may have
    // been waiting for the chapter that the importer has just finished. The run
    // goes on with the next call.
    kImported,
    // Allocate the importer (ShelfImporter::Allocate()). The run has begun. If
    // the importer does not fit, call ShelfImporter::Fail(), Failed(), and
    // End(false, ...).
    kAllocate,
    kEnd,         // Call End(false, ...).
    kReopened,    // The shelf has opened the bundle again. Pass it to the page finder (PageFinder::Book()).
    kUnreadable,  // The shelf could not open the bundle again. Show a note.
    // Step the page finder. Once it has opened the chapter shown, or has failed
    // to, call CancelSearch().
    kReseat,
  };
  // Advances the import for one slice. `shown` is the page on the panel. The
  // run ends after the current chapter if the viewer showed the kept page, or
  // if the viewer needs its memory to prepare a page of that chapter.
  Work Step(const Shown& shown, bool showedKeptPage, const core::Deadline& deadline) noexcept;

  // The page that a press requests.
  enum class Destination : std::uint8_t {
    kKeptPage,     // The next page, which the panel can show without the memory for pages.
    kNextPage,     // The next page of the same chapter, which the viewer has to lay out.
    kNextChapter,  // The first page of the next chapter.
    kOther,        // Any other page, or a menu.
  };
  // The action that Press() requires of the viewer.
  enum class Response : std::uint8_t {
    kPass,      // Handle it as usual. If a run is importing, it pauses.
    kWait,      // Keep it. Go on calling Step() until HoldsBundle() is false, and then call Press() again.
    kShowKept,  // Show the kept page. The run pauses.
    kContinue,  // Call HandOver(), and finish the import while the reader waits.
    kRelease,   // Call End(true, ...), and handle the press as usual once the bundle is open.
  };
  // The reader pressed a button while the viewer showed chapter `chapter`.
  // `memoryOut` is whether the importer has the memory for pages.
  Response Press(std::size_t chapter, Destination destination, bool memoryOut) noexcept;
  // Stops looking for the first chapter of a run, or ends what Reseat() began.
  // It does not end a run.
  void CancelSearch() noexcept;
  // Call this after a run, once the bundle is open, if the page finder has to
  // open the chapter shown again. Start the finder's search first
  // (PageFinder::Go()). Step() then returns kReseat until CancelSearch().
  void Reseat() noexcept { state_ = State::kReseating; }
  // Ends the run, and leaves the importer and its chapter to the viewer. The
  // viewer also calls this before it opens another book, so that Step() does
  // not go on opening the bundle of the book before.
  void HandOver() noexcept { state_ = State::kNone; }

  // Ends the run. Call it only while Active() is true. End() first frees the
  // importer, and then calls `restore()`, which allocates the memory for pages
  // again and returns false if it cannot. `abandon` is whether the viewer
  // interrupts the run, which counts the current chapter as abandoned.
  //
  // kReady: pass the bundle to the page finder again (PageFinder::Book()).
  // kReopen: the bundle is closed. Call Reopen(), and then Step() until it
  // returns kReopened or kUnreadable. End() leaves this to the viewer because
  // opening the bundle also allocates memory, and the pages need theirs first.
  // kNoMemory: `restore()` returned false.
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
  // Has the shelf begin to open the bundle again. Returns the reason if it
  // cannot, and otherwise an empty text.
  [[nodiscard]] std::string_view Reopen() noexcept;

 private:
  enum class State : std::uint8_t {
    kNone,
    kChecking,         // Looking for the first chapter of a run. The importer is not allocated.
    kImporting,        // The importer is working on a chapter.
    kPaused,           // The same, but a press has come since the last call to Step().
    kBetweenChapters,  // Looking for the next chapter of the run.
    kReopening,        // The run has ended, and the shelf is opening the bundle again.
    kReseating,        // The run has ended, and the page finder is opening the chapter shown again.
  };
  Work Search(const Shown& shown, bool showedKeptPage, const core::Deadline& deadline) noexcept;
  Work Import(const core::Deadline& deadline) noexcept;
  // Whether the run is importing the text that Down needs, or has just imported
  // it. This is the rest of the chapter shown or, if the page shown is the last
  // of its chapter, the next chapter.
  bool NeededNext(const Shown& shown) const noexcept;

  BookShelf& shelf_;
  ShelfImporter& importer_;
  core::Clock& clock_;
  core::TraceStream& stream_;
  ImportAheadChooser chooser_;
  State state_ = State::kNone;
  bool restOfShown_ = false;  // Whether the last chapter chosen was the chapter shown (ForRestOf()).
  std::size_t imported_ = 0;
  std::size_t abandoned_ = 0;
};

}  // namespace bn::reader
