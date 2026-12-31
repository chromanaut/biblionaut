#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "core/clock.h"
#ifdef BN_IMPORT_JOBS
#include "core/job.h"
#endif
#include "core/storage.h"
#include "core/trace_stream.h"
#include "core/work_slice.h"
#include "epub/bundle.h"
#include "epub/memory_budget.h"
#include "reader/book_importer.h"
#include "reader/book_shelf.h"
#include "reader/chapter_titles.h"
#include "reader/wanted_start.h"
#include "reader/workspace.h"

namespace bn::reader {

class BookProgress;

// Brings the book that the shelf has open (reader/book_shelf.h) up to date for
// the book viewer (reader/book_viewer.h), a step at a time, with
// reader::BookImporter: it imports a chapter that has not been imported yet
// into the book's bundle, or makes the bundle of a book that has none that the
// viewer can use (BookShelf::ToBeMade()), from the book's EPUB.
//
// A chapter: the importer adds chapters only to a bundle made under its own
// rules. It opens the EPUB that the shelf listed, if the EPUB
// has the length that the bundle records and its ZIP directory has the
// checksum that the bundle records. Where the shelf has computed that checksum
// since the book was chosen (BookShelf::EpubChecked()), the importer compares
// only the length. That is safe only if the caller has not started storage
// again since the shelf's check: a card that someone takes out and puts back
// answers nothing until storage starts again, so until then the card cannot
// have changed. The importer then adds the chapter to the bundle that the
// shelf has open, through the shelf's own file, which the shelf opens for
// update meanwhile (BookShelf::OpenFileAgain()), so that neither of them reads
// the bundle's header and its chapters' records again. Step() returns kLending
// just before the shelf lends the file: whatever else reads the bundle must
// stop, or wait while the importer commits a chapter. Once a chapter is
// imported, ImportNext() imports another with the same EPUB open and the same
// file lent, so that a run of chapters opens the EPUB once. The importer does
// not read the EPUB's package: what a chapter needs of it is in the bundle
// (BookImporter::OpenBookOf()).
//
// The start of a chapter: where the reader waits for a page near the beginning
// of a long chapter, or at an id, the caller asks for only as much of the
// chapter as the page needs (WantedStart). The importer commits that much, and the
// bundle records the chapter as started (epub::ChapterState::kStarted). The
// caller then has the whole chapter imported in the same way as a chapter of
// which nothing is imported. What is derived from a whole chapter, its share
// of the book and the places of its entries of the contents, waits until then.
//
// A bundle: the importer opens the EPUB that the shelf listed, reads its
// package, and makes the bundle at the shelf's path for it, in the reader's
// folder, which it creates if it is missing.
//
// The importer changes the bundle's records only while it commits a chapter
// (Committing()), and nothing else may read the bundle then. Before the
// commit, it writes the chapter's segment after everything committed, so
// whatever else reads the bundle between its steps reads nothing that it
// writes.
//
// End() frees the importer and gives the file back to the shelf, which then
// reads the bundle as before, where the bundle is as the shelf read it: no
// commit is under way, and none failed, which would have closed the bundle.
// That holds after an import abandoned before its commit, too: the bundle
// does not count a segment until the commit. Otherwise, after a commit that
// failed or was abandoned partway, End() closes the bundle and returns true,
// and the caller has the shelf open it again (BookShelf::BeginReopen()). End()
// also removes a bundle that the importer began to make and did not finish, so
// that nothing mistakes it for a finished one.
//
// The caller decides when the importer is allocated (Allocate()), since it may
// have to free memory of its own first. A chapter's import needs the importer
// from its first step. Making a bundle needs it once the EPUB has been found,
// and Step() returns kNeedsImporter until then.
//
// The importer logs, in the viewer's voice, what it does: the EPUB that it
// imports a chapter or makes a bundle from, each chapter imported and how long
// that took, the bundle made, an unfinished bundle removed, and why it failed.
// It is used by one task at a time.
class ShelfImporter final {
 public:
  // Why it could not import a chapter, or make a book's bundle.
  enum class NotImported : std::uint8_t {
    kNoEpub,      // The book's EPUB is not on the card.
    kNoMemory,    // There is not enough free memory.
    kFailed,      // Importing it failed.
    kCardFailed,  // The card failed to read the EPUB as the importer opened it, or twice as it imported the chapter.
    kCardFull,    // The card had no room for what the importer wrote.
    kTooLarge,    // The book needs more memory than the importer has (BookImporter::OutOfMemory()).
    kOtherRules,  // The bundle must be rebuilt before the importer can add chapters.
  };
  // Why it could not import a chapter, for a line of log text.
  static const char* NotImportedName(NotImported why) noexcept;

  // What a step came to.
  enum class Result : std::uint8_t {
    kWorking,        // There is more to do.
    kNeedsImporter,  // The step waits until the caller has allocated the importer (Allocate()).
    kLending,        // The next step lends the bundle's file to the importer (above).
    kDone,           // The chapter is imported, or the bundle made.
    kFailed,         // It failed: Why() returns why.
  };

  // The shelf, services and optional book progress must outlast the importer.
  // `budget` is the memory budget that the importer imports with: the
  // device's (epub/memory_budget.h).
  ShelfImporter(core::Storage& storage, core::Clock& clock, core::TraceStream& stream, BookShelf& shelf,
                const epub::MemoryBudget& budget, BookProgress* progress = nullptr) noexcept;
  ShelfImporter(const ShelfImporter&) = delete;
  ShelfImporter& operator=(const ShelfImporter&) = delete;
  ~ShelfImporter() = default;
  bool WaitingForJob() const noexcept { return importer_ && importer_->WaitingForJob(); }
  bool JobWillWake() const noexcept { return importer_ && importer_->JobWillWake(); }
#ifdef BN_IMPORT_JOBS
  void UseJobs(core::JobExecutor& executor) noexcept { jobs_ = &executor; }
#endif

  // Begins importing chapter `chapter` of the book that the shelf has open,
  // which began at `nowUs`, or making the bundle of the book that the shelf
  // could not open, which records `madeBy` as its maker. The importer keeps
  // `madeBy` as a view, so it must stay valid until End(). Call End() first
  // if something else was begun. With `start`, only the start of the chapter is
  // imported, where that is worthwhile (epub::ChapterImporter::StopAfter()).
  void BeginChapter(std::size_t chapter, std::uint64_t nowUs, WantedStart start = {}) noexcept;
  void BeginBundle(std::string_view madeBy, std::uint64_t nowUs) noexcept;
  // The start of the chapter being imported is enough now: the reader waits for
  // it. Does nothing for an id, which the importer may have passed.
  void StopAfter(const WantedStart& start) noexcept;
  // Allocates the importer, about 150 KB plus picture sizes, and more with
  // PSRAM (docs/book-importer.md). False if there is not enough memory, and
  // then nothing stays allocated.
  [[nodiscard]] bool Allocate() noexcept;
  // Does the next step: one step of the importer, or of finding the EPUB.
  Result Step(const core::Deadline* deadline = nullptr) noexcept;
  // After a chapter's import (Step() returned kDone), begins importing chapter
  // `chapter` too, which began at `nowUs`, with the EPUB that is open and the
  // file that is lent. False, with nothing begun, where no chapter has just
  // been imported. Where the importer cannot begin the chapter, ImportNext()
  // fails the import (Fail()) and still returns true, and Step() then returns
  // kFailed.
  [[nodiscard]] bool ImportNext(std::size_t chapter, std::uint64_t nowUs) noexcept;
  // Records that the import failed for `why`, logs it, and makes Step()
  // return kFailed: for the caller's own reasons, such as no memory for the
  // importer.
  void Fail(NotImported why) noexcept;
  // Frees the importer, gives the bundle's file back to the shelf, and removes
  // a bundle that was begun and not finished (above). Returns true if the
  // shelf has closed the bundle, and must open it again.
  [[nodiscard]] bool End() noexcept;

  // Terminal storage failure. Free the importer without reopening or
  // trying to remove the interrupted bundle on a blocked card.
  void Discard() noexcept {
    titles_.reset();
    window_.reset();
    importer_.reset();
  }

  // Both kinds of import return the file and free the importer before
  // restoring borrowed page buffers. Only then may a reopen allocate.
  enum class Finish : std::uint8_t { kReady, kReopen, kNoMemory };
  template <typename Restore>
  [[nodiscard]] Finish EndAndRestore(Restore restore) noexcept {
    const bool closed = End();
    if (!restore()) {
      return Finish::kNoMemory;
    }
    return closed ? Finish::kReopen : Finish::kReady;
  }

  // Whether the importer is committing a chapter, while nothing else may read
  // the bundle.
  bool Committing() const noexcept;
  // The chapter being imported, and how many documents the book's spine has.
  std::size_t Chapter() const noexcept { return chapter_; }
  std::size_t Documents() const noexcept { return book_.documents; }
  // The book's title, once the importer has read its package while it makes
  // the bundle; empty otherwise.
  std::string_view Title() const noexcept;
  // Why the last import that failed did not succeed, and whether it failed
  // because the EPUB of a book whose bundle was being made is not a ZIP file.
  NotImported Why() const noexcept { return why_; }
  bool NotZip() const noexcept { return notZip_; }
  // How many chapters it has imported, and of how many chapters it has imported
  // only the start; and how many bundles it has made.
  std::size_t ChaptersImported() const noexcept { return imported_; }
  std::size_t ChaptersStarted() const noexcept { return started_; }
  std::size_t BooksMade() const noexcept { return made_; }

 private:
  // How far the work has progressed.
  enum class State : std::uint8_t {
    kIdle,      // Nothing is begun.
    kLooking,   // A chapter: the importer opens the EPUB, if it has the length that the bundle records,
    kOpening,   // and checks that it is the bundle's EPUB.
    kLending,   // The shelf lends the bundle's file.
    kPaths,     // The importer reads the book's paths from the bundle, and begins the chapter.
    kChapter,   // The importer imports the chapter into the shelf's bundle.
    kHeadings,  // The chapter is committed. Cache headings in the idle ZIP window.
    kImported,  // The chapter is imported.
    kFinding,   // A bundle: the EPUB that the shelf listed is looked for,
    kReading,   // the importer opens it and reads its package,
    kMaking,    // and the importer makes the bundle.
    kMade,      // The bundle is made.
    kFailed,    // The work failed (why_).
  };

  // A step in each state that does something.
  Result LookStep() noexcept;
  Result OpenStep() noexcept;
  Result LendStep() noexcept;
  Result PathsStep() noexcept;
  Result ChapterStep(const core::Deadline* deadline) noexcept;
  Result FindStep() noexcept;
  Result ReadStep() noexcept;
  Result MakeStep() noexcept;
  // Fail(), returning kFailed.
  Result Failed(NotImported why) noexcept;
  // Why the importer, which has just failed, could not read the EPUB, or
  // import a chapter from it.
  NotImported WhyNotRead() const noexcept;

  core::Storage& storage_;
  core::Clock& clock_;
  core::TraceStream& stream_;
  BookShelf& shelf_;
  BookProgress* progress_;
  epub::MemoryBudget budget_;
  WorkspacePtr<BookImporter> importer_;
#ifdef BN_IMPORT_JOBS
  core::JobExecutor* jobs_ = nullptr;
#endif
  std::optional<WorkspaceRegion> window_;
  WorkspacePtr<ChapterTitles> titles_;

  // What it is doing: making a bundle, and not importing a chapter; how far
  // it has progressed; the chapter, and what the bundle records of the book,
  // which the EPUB must match; the EPUB, once found; when the EPUB that a
  // bundle is made from was last written, and the maker the bundle records;
  // and when the work began.
  bool making_ = false;
  State state_ = State::kIdle;
  std::size_t chapter_ = 0;
  WantedStart start_;  // How much of the chapter to import.
  epub::BundleBook book_;
  std::string epubPath_;
  std::string bundlePath_;  // The importer's, while the bundle's file is lent.
  std::uint32_t epubModified_ = 0;
  std::string_view madeBy_;
  std::uint64_t beganUs_ = 0;
  // The shelf has lent the importer the bundle's file; the shelf has closed
  // the bundle, which it must open again; the importer has written some of the
  // bundle it makes, which End() removes unless it is finished.
  bool lent_ = false;
  bool closed_ = false;
  bool begun_ = false;
  // Why the last import that failed did not succeed.
  NotImported why_ = NotImported::kNoEpub;
  bool notZip_ = false;
  std::size_t imported_ = 0;
  std::size_t started_ = 0;
  std::size_t made_ = 0;
};

}  // namespace bn::reader
