#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string_view>

#include "core/block_file.h"
#include "core/inflate.h"
#ifdef BN_IMPORT_JOBS
#include "core/job.h"
#endif
#include "core/storage.h"
#include "core/work_slice.h"
#include "draw/picture_size.h"
#include "epub/book_bundle.h"
#include "epub/book_files.h"
#include "epub/bundle.h"
#include "epub/chapter_import.h"
#include "epub/css.h"
#include "epub/css_rules.h"
#include "epub/document_sheets.h"
#include "epub/import_sources.h"
#ifdef BN_IMPORT_JOBS
#include "epub/xml_jobs.h"
#endif
#include "books/workspace.h"
#include "epub/memory_budget.h"
#include "epub/package.h"
#include "epub/xml.h"
#include "epub/zip.h"

namespace bn::reader {

// Imports a book on the device: builds the bundle of an EPUB, and imports the
// documents of its spine into the bundle as chapters, one at a time and in any
// order. docs/book-importer.md explains the design.
//
// Each function that begins a piece of work returns false if the work failed at
// once. Otherwise call Step() until it returns false, and then check
// CurrentState(). Call them in this order:
//
//   OpenBook() or OpenBookOf()
//   BeginBundle()                     only after OpenBook()
//   BeginAdding() or BeginAddingTo()
//   BeginChapter()                    once for each chapter
//   CloseBundle(), Close()
//
// BeginReading() opens a bundle only to read it, with or without an open book.
// A call out of order fails. After any failure, call Close() or open a book
// again.
//
// The caller may pause or call Close() between any two steps. The bundle keeps
// every chapter that the importer has already committed.
//
// Check HasMemory() after construction. The importer occupies about 40 KB
// itself, and allocates at least 109 KB more. Used by one task.
class BookImporter {
 public:
  // The importer's current work, or what it has open.
  enum class State : std::uint8_t {
    kNothing,         // No book is open.
    kOpeningPackage,  // Open the EPUB to read its package.
    kOpeningToSum,    // Open the EPUB to verify the directory checksum.
    kOpeningChecked,  // Open an EPUB that the shelf already checked.
    kSumming,         // Compute the ZIP directory checksum.
    kReadingPackage,  // Read the package.
    kBookOpen,        // A book is open, and no bundle is.
    kMakingBundle,    // Building the book's bundle.
    kOpeningToAdd,    // Opening a bundle for adding chapters,
    kReadingPaths,    // then reading its table of paths.
    kAdding,          // The bundle is open for adding chapters.
    kImporting,       // Importing a chapter,
    kCommitting,      // or committing it.
    kOpeningToRead,   // Opening a bundle for reading.
    kReading,         // The bundle is open for reading.
    kFailed,          // The work failed. Failed() returns the reason.
  };

  // The part of the work that failed.
  enum class Failure : std::uint8_t {
    kNone,
    kOutOfTurn,         // A call out of order.
    kBookNotOpened,     // Opening the EPUB's file.
    kNotZip,            // Reading the EPUB as a ZIP file.
    kPackage,           // Reading the book's package.
    kBundleNotCreated,  // Creating the bundle's file.
    kBundleNotMade,     // Building the bundle in that file.
    kNotAddedTo,        // Opening the bundle for adding chapters.
    kSpine,             // Reading the bundle's record of a document of the spine.
    kNotImported,       // Importing a chapter. A damaged chapter does not cause this.
    kNotCommitted,      // Committing a chapter.
    kNotRead,           // Opening the bundle for reading.
    kNotTheBook,        // The bundle was not built from this EPUB.
    kCardNotRead,       // The card failed to read the EPUB or the bundle. The current chapter is not committed.
  };

  // Returns a description of `failure` for a log, such as "the importer cannot
  // read the book's package".
  static const char* FailureName(Failure failure) noexcept;

  // `storage` must outlast the importer, and so must `workspace`, in which the
  // importer allocates its memory. Without a workspace, it uses the heap.
  // `budget` is the device's (epub::BudgetForPsram()).
  BookImporter(core::Storage& storage, const epub::MemoryBudget& budget, ReaderWorkspace* workspace = nullptr) noexcept;

  BookImporter(const BookImporter&) = delete;
  BookImporter& operator=(const BookImporter&) = delete;
  ~BookImporter() = default;
  // Makes Step() return between parsing a piece of a chapter's text and handling
  // its events, so that the longest step is shorter.
  void SplitBatches() noexcept { importer_.SplitBatches(); }
  // Returns whether the importer is waiting for the worker on the second core.
  // The caller must then end its slice. It may sleep only if JobWillWake()
  // returns true.
  bool WaitingForJob() const noexcept {
#ifdef BN_IMPORT_JOBS
    return waiting_;
#else
    return false;
#endif
  }
  bool JobWillWake() const noexcept {
#ifdef BN_IMPORT_JOBS
    return waiting_ && jobs_->WillWake();
#else
    return false;
#endif
  }

#ifdef BN_IMPORT_JOBS
  // Makes a worker parse the text of chapters. Call this before opening a book.
  // `executor` must outlast the importer.
  void UseJobs(core::JobExecutor& executor) noexcept;
#endif

  // Returns whether the importer could allocate its memory. If not, the caller
  // must not use the importer.
  bool HasMemory() const noexcept {
    return window_ && !xmlMemory_.empty() && !sharedMemory_.empty() && work_ && characters_;
  }
  const epub::MemoryBudget& Budget() const noexcept { return budget_; }
  // Returns how much memory the package reader has: the piece that it shares
  // with the table of rules, and the chapter importer's working memory.
  std::size_t PackageBytes() const noexcept { return sharedMemory_.size() + BytesOf(work_).size(); }

  // Closes everything, opens the EPUB at `path`, and begins reading its
  // package. The importer keeps `path` as a view until Close(), to open the
  // EPUB again after a failed read. If the card fails, the failure is
  // kCardNotRead, and the EPUB may be good.
  [[nodiscard]] bool OpenBook(std::string_view path) noexcept;
  // The values that OpenBookOf() compares to check that a bundle was built from
  // an EPUB: the EPUB's length and the checksum of its ZIP directory, or only
  // the length. Pass kLengthOnly only if you have compared the checksum since
  // the last start of storage (core::Storage::Start()).
  enum class Check : std::uint8_t { kDirectory, kLengthOnly };
  // Opens the EPUB at `path` for adding chapters to a bundle, and does not read
  // its package. Fails with kNotTheBook if `book`, which the bundle records,
  // does not match the EPUB. Keeps `path` as OpenBook() does. Call Step()
  // to finish opening the file even with kLengthOnly.
  [[nodiscard]] bool OpenBookOf(std::string_view path, const epub::BundleBook& book,
                                Check check = Check::kDirectory) noexcept;
  // Begins building the bundle of the open book at `path`, and overwrites any
  // file there. The bundle records `epubModified`, the time at which the EPUB
  // was last written, and as much of `madeBy`, the name of the program, as it
  // has room for. Call this only after OpenBook(), and before BeginAdding() or
  // BeginAddingTo(), which discard the package's list of files.
  [[nodiscard]] bool BeginBundle(std::string_view path, std::uint32_t epubModified, std::string_view madeBy) noexcept;
  // Begins opening the bundle at `path`, which must belong to the open book,
  // for adding chapters. Keeps `path` as a view until CloseBundle() or Close().
  [[nodiscard]] bool BeginAdding(std::string_view path) noexcept;
  // Begins adding chapters to `bundle`, which must belong to the open book and
  // which the caller has open through `file`, in mode kUpdate. The importer
  // uses both objects until CloseBundle() or Close(), and does not close them.
  // It keeps `path`, the path of `file`, as a view until then, to open the file
  // again after a failed read. If that fails, `file` stays closed.
  //
  // After each commit, `bundle` is up to date, and the caller can read it. If a
  // commit fails, or the caller abandons one, the caller must open `bundle`
  // again.
  [[nodiscard]] bool BeginAddingTo(epub::Bundle& bundle, core::BlockFile& file, std::string_view path) noexcept;
  // Begins importing document `chapter` of the spine into the open bundle, and
  // committing it. If the spine's item is not a document, or has no file, the
  // importer only commits a record that states this.
  //
  // If `start` is set, the importer may import and commit only the start of the
  // chapter (epub::ChapterImporter::StopAfter()). If it does, the record's state
  // is kStarted, and the caller must import the whole chapter later. The importer
  // sets `start.documentBytes` itself, and keeps `start.id` as a view until the
  // commit.
  [[nodiscard]] bool BeginChapter(std::size_t chapter, const epub::ChapterStart& start = {}) noexcept;
  // Makes the current import stop after `start`, as BeginChapter() does. Does
  // nothing if the importer is not importing a chapter.
  void StopAfter(const epub::ChapterStart& start) noexcept;
  // Begins opening the bundle at `path` for reading. No bundle may be open.
  [[nodiscard]] bool BeginReading(std::string_view path) noexcept;

  // Does the next step of the work. Returns true if there is more to do. With a
  // `deadline`, a step that handles a chapter's text also returns between two
  // XML events once the deadline has passed.
  [[nodiscard]] bool Step(const core::Deadline* deadline = nullptr) noexcept;

  // Closes the bundle, abandons any work on it, and leaves the book open.
  void CloseBundle() noexcept;
  // Closes everything, and abandons any work.
  void Close() noexcept;

  State CurrentState() const noexcept { return state_; }
  // Return the part that failed, and the status that the failing code returned,
  // such as "no container", or kNone and "" if no work has failed.
  Failure Failed() const noexcept { return failure_; }
  const char* FailedStatus() const noexcept { return failedStatus_; }
  // Returns whether the work failed because the card had no room for the
  // bundle.
  bool CardFull() const noexcept { return cardFull_; }
  // Returns whether the work failed because the book needs more memory than the
  // importer has for its package, its paths, or its picture sizes. The same
  // import fails again with the same memory.
  bool OutOfMemory() const noexcept { return outOfMemory_; }

  // Return the open book's package, the bundle builder, and the open bundle with
  // its file. The package has no list of files after the importer has opened a
  // bundle for adding chapters. After BeginAddingTo(), the bundle and the file
  // are the caller's.
  const epub::Package& Package() const noexcept { return package_; }
  const epub::BookBundler& Bundler() const noexcept { return bundler_; }
  epub::Bundle& Bundle() noexcept { return *bundleUsed_; }
  core::BlockFile& BundleFile() noexcept { return *bundleFileUsed_; }
  // Returns a page of memory (epub::kBundlePageBytes) that the caller may use
  // while a bundle is open for reading.
  std::span<std::uint8_t> SparePage() noexcept { return records_; }
  // Returns memory of epub::kCharacterSetBytes, in which the chapter importer
  // collects a chapter's characters. The caller may use it while the importer is
  // not importing a chapter.
  std::span<std::uint8_t> SpareCharacters() noexcept { return BytesOf(characters_); }

  // Returns the size of the current document when inflated, as the bundle's
  // spine records it.
  std::uint32_t DocumentBytes() const noexcept { return documentBytes_; }

  // Returns the record of the current or last chapter, once its commit has
  // begun.
  const epub::BundleChapter& Record() const noexcept { return record_; }
  // Returns the ZIP window while a bundle is open for adding and no chapter is
  // being imported, such as after a commit, and otherwise an empty span. The
  // caller may use it until it begins the next chapter or closes the importer.
  std::span<std::byte> AfterCommit() noexcept {
    return state_ == State::kAdding ? std::as_writable_bytes(BytesOf(window_)) : std::span<std::byte>{};
  }
  // For the current or last chapter, return whether it had a document to import,
  // how many steps the chapter importer needed, and whether the importer began
  // the chapter again because the card failed a read. The steps do not include
  // the failed attempt.
  bool HadDocument() const noexcept { return hadDocument_; }
  std::uint32_t ChapterSteps() const noexcept { return chapterSteps_; }
  bool ChapterBegunAgain() const noexcept { return begunAgain_; }
  // The parts of the importer, for reports on their use of memory and work.
  const epub::ChapterImporter& Importer() const noexcept { return importer_; }
  // Call this only between chapters, because the worker may be using the parser
  // during one.
  const epub::XmlParser& Parser() const noexcept { return xml_; }
  const epub::CssRules& Rules() const noexcept { return rules_; }
  const epub::DocumentSheets& Sheets() const noexcept { return sheets_; }

 private:
  void Fail(Failure failure, const char* status) noexcept;
  // Fails with kCardNotRead and the status of the file that failed.
  void FailForCard() noexcept;
  // Fails with kCardNotRead if the card failed a read of the EPUB, and
  // otherwise with `failure`.
  void FailBook(Failure failure, const char* status) noexcept;
  // Opens each failed file again. If it cannot, fails with kCardNotRead and
  // returns false.
  bool OpenFailedAgain() noexcept;
  // Begins committing record_ as the current chapter.
  bool BeginCommit() noexcept;
  // Begins importing the current chapter's document.
  bool BeginDocument() noexcept;
  // Returns how many reads of the EPUB and of the bundle have failed since
  // their files were opened.
  std::uint32_t FailedReads() const noexcept;
  // Open the directory and entry handles in separate steps.
  bool BeginOpen(std::string_view path, State opening) noexcept;
  bool OpenFile(core::BlockFile& file) noexcept;
  bool OpenZip() noexcept;
  // Records that the book is open.
  void HaveBook() noexcept;
  // Each of these does one step of the work that its name states.
  bool SumDirectory() noexcept;
  bool ReadPackage() noexcept;
  // Fails with kCardNotRead if the card failed a read of the bundle, and
  // otherwise with kNotAddedTo.
  void FailToAdd(epub::BundleStatus status) noexcept;
  // Discards the package's list of files, so that the table of rules and the
  // chapter importer can use its memory. Then reads the book's language from the
  // open bundle, and begins reading the table of paths. Returns false if the
  // importer already has the table, or if the work failed.
  bool BeginPaths() noexcept;
  bool ReadPaths() noexcept;
  void ForgetPaths() noexcept;
  bool MakeBundle() noexcept;
  bool OpenBundle() noexcept;
  // Prepares the open bundle for its first chapter, once the importer has the
  // table of paths.
  void BeginAddingChapters() noexcept;
  bool Import(const core::Deadline* deadline) noexcept;
  bool Commit() noexcept;

  // A separate piece of memory, from a region of the workspace, or from the
  // heap without a workspace.
  template <std::size_t Bytes>
  struct alignas(8) Piece {
    std::array<std::uint8_t, Bytes> bytes{};
  };
  template <std::size_t Bytes>
  static WorkspacePtr<Piece<Bytes>> Take(WorkspaceRegion* region) noexcept {
    return MakeIn<Piece<Bytes>>(region);
  }
  template <std::size_t Bytes>
  static std::span<std::uint8_t> BytesOf(const WorkspacePtr<Piece<Bytes>>& piece) noexcept {
    return piece ? std::span<std::uint8_t>(piece->bytes) : std::span<std::uint8_t>();
  }
  // Allocates a piece whose size the budget sets, and returns its bytes, or an
  // empty span if that failed. `words` owns the memory, in units of eight bytes
  // so that it has the alignment of a Piece.
  static std::span<std::uint8_t> TakeBytes(WorkspacePtr<std::uint64_t[]>& words, std::size_t bytes,
                                           WorkspaceRegion* region) noexcept;

  core::Storage& storage_;
  State state_ = State::kNothing;
  bool bookOpen_ = false;
  Failure failure_ = Failure::kNone;
  const char* failedStatus_ = "";
  bool cardFull_ = false;
  bool outOfMemory_ = false;

  std::size_t chapter_ = 0;
  epub::ChapterStart start_;  // How much of the chapter to import.
  epub::BundleChapter record_;
  std::uint32_t documentBytes_ = 0;
  bool hadDocument_ = false;
  std::uint32_t chapterSteps_ = 0;
  std::uint32_t failedReads_ = 0;  // FailedReads() when the chapter's import began.
  bool begunAgain_ = false;        // Whether the importer began the chapter again after a failed read.

#ifdef BN_IMPORT_JOBS
  bool waiting_ = false;
  bool readingAhead_ = false;
  bool replay_ = false;
#endif

  // Aligned, and a multiple of four bytes long, so that the card's driver can
  // transfer directly into them. The importer opens the EPUB twice, once for
  // the directory and once for the entries (docs/zip.md).
  alignas(4) std::array<std::uint8_t, 4096> directoryBuffer_{};
  alignas(4) std::array<std::uint8_t, 4096> entriesBuffer_{};
  alignas(4) std::array<std::uint8_t, epub::kBundlePageBytes> bundleBuffer_{};
  // The bundle builder works in page_, and gathers records in records_. Later,
  // page_ belongs to bundle_.
  alignas(4) std::array<std::uint8_t, epub::kBundlePageBytes> page_{};
  alignas(4) std::array<std::uint8_t, epub::kBundlePageBytes> records_{};
  epub::MemoryBudget budget_;
  WorkspacePtr<Piece<core::Inflater::kWindowBytes>> window_;
  WorkspacePtr<std::uint64_t[]> xmlWords_;
  std::span<std::uint8_t> xmlMemory_;
  // The piece that the package reader and the table of rules share, the part of
  // it for the table, and the piece for the table of paths. The package reader
  // also uses `work_`.
  WorkspacePtr<std::uint64_t[]> sharedWords_;
  std::span<std::uint8_t> sharedMemory_;
  std::span<std::uint8_t> rulesMemory_;
  WorkspaceRegion* pathSpace_;
  WorkspacePtr<std::uint64_t[]> pathWords_;
  // The bundle's table of paths, in `pathWords_`, how many of its bytes the
  // importer has read, and their checksum.
  std::span<std::uint8_t> pathTable_;
  std::size_t pathsRead_ = 0;
  std::uint32_t pathsSum_ = 0;
  // The book's language, from its bundle.
  std::array<std::uint8_t, epub::kSegmentMostLanguage> languageRoom_{};
  std::string_view language_;
  std::array<char, epub::DocumentSheets::kNamesBytes> names_{};
  std::array<std::uint8_t, epub::DocumentSheets::kStyleBytes> style_{};
  WorkspacePtr<Piece<epub::ChapterImporter::kWorkBytes>> work_;
  WorkspacePtr<Piece<epub::kCharacterSetBytes>> characters_;

  // The paths of the EPUB and of the open bundle. The caller owns the text.
  std::string_view epubPath_;
  std::string_view bundlePath_;
  core::BlockFile directoryFile_;
  core::BlockFile entriesFile_;
  epub::ZipArchive archive_;
  // For OpenBookOf(): computes the checksum of the EPUB's directory, which must
  // equal the checksum that the bundle records (directoryChecksum_).
  epub::ZipDirectorySum sum_;
  std::uint32_t directoryChecksum_ = 0;
  epub::ZipEntryReader entryReader_;
  epub::ZipBookFiles files_;
  epub::XmlParser xml_;
  epub::Package package_;
  epub::BookPaths paths_;  // Finds the chapter or the picture at a path.
  // Opens the pictures that the open bundle lists. Set while a bundle is open
  // for adding chapters.
  std::optional<epub::BundlePictures> pictures_;
  // Empty if the table of paths leaves no room for it in the workspace.
  // Import() then creates a sizer in the parser's memory for each chapter that
  // needs one.
  WorkspacePtr<draw::PictureSizes> sizer_;
  epub::BookBundler bundler_;
  // The importer's own bundle and file, and pointers to the bundle and file in
  // use, which are the caller's after BeginAddingTo().
  core::BlockFile bundleFile_;
  epub::Bundle bundle_;
  epub::Bundle* bundleUsed_ = &bundle_;
  core::BlockFile* bundleFileUsed_ = &bundleFile_;
  epub::CssReader css_;
  epub::CssRules rules_;
  epub::DocumentSheets sheets_;
  epub::ChapterImporter importer_;
  std::optional<epub::ZipChapterDocument> document_;  // The document of the current chapter.
#ifdef BN_IMPORT_JOBS
  // Declared last, so that it is destroyed before the entry reader and its
  // window.
  std::unique_ptr<epub::XmlJobs> jobs_;
  void StopJobs() noexcept;
#endif
};

}  // namespace bn::reader
