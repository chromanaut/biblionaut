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
#include "books/book_importer.h"
#include "books/book_shelf.h"
#include "books/chapter_titles.h"
#include "books/wanted_start.h"
#include "books/workspace.h"
#include "core/storage.h"
#include "core/trace_stream.h"
#include "core/work_slice.h"
#include "epub/bundle.h"
#include "epub/memory_budget.h"

namespace bn::reader {

class BookProgress;

// Imports chapters into the bundle that the shelf has open, or makes the bundle
// of a book that has no usable bundle (docs/shelf-importer.md).
//
// Call BeginChapter() or BeginBundle(), then Step() until it returns kDone or
// kFailed, and then End(). Call Allocate() before the first step of a chapter,
// and for a bundle when Step() returns kNeedsImporter.
//
// After a chapter, ImportNext() imports another with the same EPUB and the same
// file open, before End().
//
// From kLending until End(), the importer writes through the shelf's file.
// Other code can still read the bundle through the shelf between two steps,
// except while Committing() returns true.
//
// The caller must not start storage again between opening a book and importing
// its chapters, because the importer relies on the shelf's check of the EPUB
// (BookShelf::EpubChecked()).
//
// Used by one task.
class ShelfImporter final {
 public:
  // The reason for a failure.
  enum class NotImported : std::uint8_t {
    kNoEpub,      // The EPUB is not on the card, or another file is at its path.
    kNoMemory,    // The importer does not fit in the free memory.
    kFailed,      // The importer failed for another reason.
    kCardFailed,  // There is no card, or it failed a read. Importing a chapter fails only after a second failed read.
    kCardFull,    // The card has no room for the bundle.
    kTooLarge,    // The book needs more memory than the importer has (BookImporter::OutOfMemory()).
    kOtherRules,  // An importer with other import rules made the bundle.
  };
  // Returns a description of `why` for a log.
  static const char* NotImportedName(NotImported why) noexcept;

  // The result of a step.
  enum class Result : std::uint8_t {
    kWorking,        // There is more to do.
    kNeedsImporter,  // Call Allocate(), and then Step() again.
    kLending,        // The next step lends the bundle's file to the importer.
    kDone,           // The chapter is imported, or the bundle is made.
    kFailed,         // The work failed. Why() returns the reason.
  };

  // All the references, and `progress` if it is not null, must outlast this
  // object. `budget` is the device's (epub::BudgetForPsram()).
  ShelfImporter(core::Storage& storage, core::Clock& clock, core::TraceStream& stream, BookShelf& shelf,
                const epub::MemoryBudget& budget, BookProgress* progress = nullptr) noexcept;
  ShelfImporter(const ShelfImporter&) = delete;
  ShelfImporter& operator=(const ShelfImporter&) = delete;
  ~ShelfImporter() = default;
  // Return the results of BookImporter's functions of the same names.
  bool WaitingForJob() const noexcept { return importer_ && importer_->WaitingForJob(); }
  bool JobWillWake() const noexcept { return importer_ && importer_->JobWillWake(); }
#ifdef BN_IMPORT_JOBS
  // Makes each importer that Allocate() creates parse text on a second core.
  // `executor` must outlast this object.
  void UseJobs(core::JobExecutor& executor) noexcept { jobs_ = &executor; }
#endif

  // BeginChapter() begins importing chapter `chapter` of the book that the
  // shelf has open. With `start`, the importer may import only the start of the
  // chapter (epub::ChapterImporter::StopAfter()). BeginBundle() begins making
  // the bundle of the book that the shelf could not open. The bundle records
  // `madeBy`, which must stay valid until End(). `nowUs` is the time at which
  // the work began, for the log. If other work has begun, call End() first.
  void BeginChapter(std::size_t chapter, std::uint64_t nowUs, WantedStart start = {}) noexcept;
  void BeginBundle(std::string_view madeBy, std::uint64_t nowUs) noexcept;
  // Makes the current chapter's import stop after `start`, because the reader
  // is now waiting for it. Does nothing if `start` has an id, because the
  // importer may have passed that element already.
  void StopAfter(const WantedStart& start) noexcept;
  // Allocates the importer, which needs about 150 KB without PSRAM
  // (docs/book-importer.md, Memory), in the shelf's workspace if it is
  // reserved, and otherwise on the heap. Returns false, and keeps nothing
  // allocated, if the memory does not suffice.
  [[nodiscard]] bool Allocate() noexcept;
  // Does the next step. `deadline` is for BookImporter::Step().
  Result Step(const core::Deadline* deadline = nullptr) noexcept;
  // Queues another chapter after Step() returns kDone for a chapter.
  // Returns false if no completed chapter is open. The next Step() reads
  // the spine entry and reports any failure.
  [[nodiscard]] bool ImportNext(std::size_t chapter, std::uint64_t nowUs) noexcept;
  // Makes the work fail for `why`, and logs it. The caller uses this for its
  // own reasons, such as kNoMemory.
  void Fail(NotImported why) noexcept;
  // Frees the importer, returns the bundle's file to the shelf, and removes a
  // new bundle that is not finished. Returns true if the shelf has closed the
  // bundle, for example because a commit failed or was interrupted. The caller
  // must then call BookShelf::BeginReopen().
  [[nodiscard]] bool End() noexcept;

  // Frees the importer without using the card. Call this instead of End() only
  // if storage has failed for good.
  void Discard() noexcept {
    titles_.reset();
    window_.reset();
    importer_.reset();
  }

  // Calls End(), and then `restore`, which allocates the memory of the viewer's
  // pages again and returns false if it cannot. After kReopen, the caller must
  // call BookShelf::BeginReopen(). Opening the bundle also allocates memory, and
  // the pages need theirs first.
  enum class Finish : std::uint8_t { kReady, kReopen, kNoMemory };
  template <typename Restore>
  [[nodiscard]] Finish EndAndRestore(Restore restore) noexcept {
    const bool closed = End();
    if (!restore()) {
      return Finish::kNoMemory;
    }
    return closed ? Finish::kReopen : Finish::kReady;
  }

  // Returns whether the importer is committing a chapter. Nothing else may read
  // the bundle then.
  bool Committing() const noexcept;
  // Return the current or last chapter, and the number of documents in the
  // book's spine.
  std::size_t Chapter() const noexcept { return chapter_; }
  std::size_t Documents() const noexcept { return book_.documents; }
  // Returns the book's title while the importer makes its bundle, and otherwise
  // an empty text.
  std::string_view Title() const noexcept;
  // Return the reason for the last failure, and whether the importer failed to
  // make a bundle because the EPUB is not a ZIP file.
  NotImported Why() const noexcept { return why_; }
  bool NotZip() const noexcept { return notZip_; }
  // Return how many whole chapters and how many starts of chapters this object
  // has imported, and how many bundles it has made.
  std::size_t ChaptersImported() const noexcept { return imported_; }
  std::size_t ChaptersStarted() const noexcept { return started_; }
  std::size_t BooksMade() const noexcept { return made_; }

 private:
  // The progress of the work.
  enum class State : std::uint8_t {
    kIdle,      // No import is active.
    kLooking,   // Check the EPUB's length and the bundle's import rules.
    kOpening,   // Open the EPUB.
    kChecking,  // Verify that the EPUB matches the bundle.
    kVerified,  // Notify the viewer before the shelf lends its file.
    kLending,   // Reopen the bundle for writing.
    kLanguage,  // Read the language from the lent file.
    kPaths,     // Read the book's paths from the bundle.
    kStarting,  // Read the spine entry for the first or a subsequent chapter.
    kChapter,   // Import and commit the chapter.
    kHeadings,  // Cache headings in the idle ZIP window.
    kImported,  // The chapter is imported.
    kFinding,   // Locate the EPUB.
    kReading,   // Open the EPUB and read its package.
    kFolder,    // Prepare the bundle folder.
    kCreating,  // Create the empty file.
    kMaking,    // Write the bundle.
    kMade,      // The bundle is made.
    kFailed,    // The work failed for why_.
  };

  // Each of these does one step in one state.
  Result LookStep() noexcept;
  Result OpenStep() noexcept;
  Result CheckStep() noexcept;
  Result VerifiedStep() noexcept;
  Result LendStep() noexcept;
  Result LanguageStep() noexcept;
  Result PathsStep() noexcept;
  Result StartStep() noexcept;
  Result ChapterStep(const core::Deadline* deadline) noexcept;
  Result FindStep() noexcept;
  Result ReadStep() noexcept;
  Result FolderStep() noexcept;
  Result CreateStep() noexcept;
  Result MakeStep() noexcept;
  // Calls Fail() and returns kFailed.
  Result Failed(NotImported why) noexcept;
  // Returns the reason for the importer's last failure.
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

  // The current work.
  bool making_ = false;  // Whether the work is a bundle, and not a chapter.
  State state_ = State::kIdle;
  std::size_t chapter_ = 0;
  WantedStart start_;      // How much of the chapter to import.
  epub::BundleBook book_;  // The book as its bundle records it.
  std::string epubPath_;
  std::string bundlePath_;          // The importer keeps a view of this while it has the bundle's file.
  std::uint32_t epubModified_ = 0;  // When the EPUB was last written.
  std::string_view madeBy_;         // The name that a new bundle records as its maker.
  std::uint64_t beganUs_ = 0;       // When the work began.
  bool lent_ = false;               // Whether the importer has the bundle's file.
  bool closed_ = false;             // Whether the shelf has closed the bundle, and must open it again.
  bool begun_ = false;              // Whether End() must remove a new bundle that is not finished.
  // The reason for the last failure.
  NotImported why_ = NotImported::kNoEpub;
  bool notZip_ = false;
  std::size_t imported_ = 0;
  std::size_t started_ = 0;
  std::size_t made_ = 0;
};

}  // namespace bn::reader
