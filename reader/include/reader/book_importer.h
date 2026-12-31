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
#include "epub/memory_budget.h"
#include "epub/package.h"
#include "epub/xml.h"
#include "epub/zip.h"
#include "reader/workspace.h"

namespace bn::reader {

// Imports a book on the device: builds the bundle of an EPUB (epub/bundle.h,
// epub/book_bundle.h), and imports the documents of its spine into it as
// chapters (epub/chapter_import.h), one at a time and in whatever order the
// caller requests them. The import check imports with it
// (checks/import_check.h), and so would a reading application that imports
// its own books.
//
// The importer does its work a piece at a time, as the readers it drives do
// theirs: the caller begins each piece, and then calls Step() until Step()
// reports that there is no more to do. In the order the caller does them:
//
//   OpenBook()      opens the EPUB and reads its package
//   OpenBookOf()    opens the EPUB that a bundle was built from
//   BeginBundle()   builds its bundle, and closes the file once it is built
//   BeginAdding()   opens a bundle of the book for adding chapters
//   BeginAddingTo() adds chapters to a bundle that the caller has open
//   BeginChapter()  imports a document of its spine, and commits it
//   BeginReading()  opens a bundle as code that only reads it would
//   CloseBundle()   closes the bundle, and leaves the book open
//   Close()         closes everything
//
// A caller may add to a bundle whether it was built a moment ago or long
// before, but the bundle must belong to the book that is open. OpenBookOf()
// opens an EPUB only if a bundle records that it was built from that EPUB:
// the EPUB must have the length the bundle records, and its ZIP directory
// the checksum the bundle records (epub::ZipDirectorySum). The importer
// computes that checksum a step at a time, unless the caller has computed it
// already (Check::kLengthOnly). It does not read the EPUB's package, which
// took up to a third of a second on an X4: the bundle records what a chapter
// needs of it, the book's language and which chapter and which picture each
// path is (epub::BookPaths), and the importer reads those from there.
//
// A step is one call into one of the readers: a step of the package reader,
// of the bundle builder, of opening the bundle, of the chapter importer or
// of a commit. The caller may pause between any two steps, and may abandon
// all the work between any two (Close()). The bundle then keeps every
// chapter committed before, and a chapter whose commit was abandoned is
// either committed or not, as when the power fails (epub/bundle.h).
//
// The chapter importer records a chapter that it could not read from the book
// as refused or cut short, and imports a chapter without a style sheet or a
// picture's size that it could not read. That is right for a book that is
// damaged. It is wrong when the card failed a read, and the bundle would keep
// the record for as long as the bundle exists. So the importer watches the
// reads of the EPUB and of the bundle while it imports a chapter
// (core::BlockFile::FailedReads()). When storage fails one, the importer
// opens the file that failed again, as it has to be before another read
// (core/storage.h), and begins the chapter again, once, because a card can
// fail one read and succeed at the next. Beginning again writes the chapter's
// segment again from its start, after everything committed, so nothing that the
// failure lost is missing from it. If storage fails another read, the importer
// fails with kCardNotRead and commits nothing, so the chapter stays not
// imported. It never begins a commit again: a commit that fails closes the
// bundle, and whoever opens the bundle next reads what the card holds
// (epub/bundle.h).
//
// The importer passes the parser, the package reader and the table of a
// book's rules the memory that its budget sets (epub/memory_budget.h). The
// package reader and the table of rules share one piece, as large as the
// larger of their two budgets, because the importer never uses both at
// once: the package reader fills the piece while the importer opens the
// book, and building the bundle reads the package there. For the same reason
// the importer lends the package reader the chapter importer's working memory,
// so that a device without PSRAM opens a book of twice as many files. Before
// the first chapter uses either, the package forgets the book's files. The
// importer reads the bundle's table of the book's paths into a piece of
// exactly its size. The importer does all its reading and writing of the card
// through the storage that the caller passes.
//
// One task uses it. With the smaller budget the importer occupies about
// 40 KB and needs another 109 KB for its inflater, XML parser, package,
// rules, chapter and character set. Standalone callers allocate separate
// pieces on the heap. In the workspace the 13 KB picture-size reader
// fits beside small path tables or reuses the finished parser's memory.
class BookImporter {
 public:
  // What it is doing, or has open.
  enum class State : std::uint8_t {
    kNothing,         // No book is open.
    kSumming,         // Opening a book: computing its ZIP directory's checksum,
    kReadingPackage,  // or reading its package.
    kBookOpen,        // A book is open, and no bundle.
    kMakingBundle,    // Building its bundle.
    kOpeningToAdd,    // Opening a bundle for adding chapters,
    kReadingPaths,    // then reading its table of the book's paths.
    kAdding,          // The bundle is open for adding chapters.
    kImporting,       // Importing a chapter,
    kCommitting,      // or committing it.
    kOpeningToRead,   // Opening a bundle for reading.
    kReading,         // The bundle is open for reading.
    kFailed,          // Something failed: Failed() returns what.
  };

  // What failed.
  enum class Failure : std::uint8_t {
    kNone,
    kOutOfTurn,         // The caller requested something out of turn.
    kBookNotOpened,     // The EPUB's file.
    kNotZip,            // The EPUB is not a ZIP file that can be read.
    kPackage,           // Its package.
    kBundleNotCreated,  // The bundle's file, which was not created.
    kBundleNotMade,     // The bundle, whose file was created.
    kNotAddedTo,        // The bundle, opened for adding chapters.
    kSpine,             // The bundle's record of a document of the spine.
    kNotImported,       // A chapter, which the chapter importer could not continue.
    kNotCommitted,      // A chapter's commit.
    kNotRead,           // The bundle, opened for reading.
    kNotTheBook,        // The EPUB, which is not the one the bundle was built from.
    kCardNotRead,       // The EPUB, or a chapter, because the card failed to read it: nothing is committed.
  };

  // What failed, in the import check's words: "the importer cannot read the
  // book's package".
  static const char* FailureName(Failure failure) noexcept;

  // `storage` has the card; `budget` is the device's.
  BookImporter(core::Storage& storage, const epub::MemoryBudget& budget, ReaderWorkspace* workspace = nullptr) noexcept;

  BookImporter(const BookImporter&) = delete;
  BookImporter& operator=(const BookImporter&) = delete;
  ~BookImporter() = default;
  void SplitBatches() noexcept { importer_.SplitBatches(); }
  // End this slice when the worker still owns the next batch. The loop
  // may sleep only if the executor will signal completion.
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
  // Before opening a book. The executor must outlive the importer.
  void UseJobs(core::JobExecutor& executor) noexcept;
#endif

  // Whether it allocated the memory it needs besides itself.
  // Without that memory, the caller must not use the importer.
  bool HasMemory() const noexcept {
    return window_ && !xmlMemory_.empty() && !sharedMemory_.empty() && work_ && characters_;
  }
  const epub::MemoryBudget& Budget() const noexcept { return budget_; }
  // The memory that the package reader has for a book's files: the piece that
  // it shares with the table of rules, and the chapter importer's.
  std::size_t PackageBytes() const noexcept { return sharedMemory_.size() + BytesOf(work_).size(); }

  // Closes whatever was open, opens the EPUB at `path`, and begins reading
  // its package. The importer keeps `path` as a view, to open the EPUB again
  // after a read that the card failed, so it must stay valid until Close().
  // False if it failed at once. A card that fails is kCardNotRead, and not
  // one of the failures that say what is wrong with the EPUB.
  [[nodiscard]] bool OpenBook(std::string_view path) noexcept;
  // How OpenBookOf() checks that an EPUB is the one a bundle was built from:
  // by its length and the checksum of its directory, or by its length alone,
  // where the caller has computed that checksum since the card was last
  // started (core::Storage::Start()) and found it to be the one the bundle
  // records.
  enum class Check : std::uint8_t { kDirectory, kLengthOnly };
  // Opens the EPUB at `path` for adding chapters to a bundle, without reading
  // its package, and keeps `path` as OpenBook() does, if it is the EPUB that
  // `book` records a bundle was built from. It fails with kNotTheBook if the
  // EPUB's length differs, or, once it has computed the checksum of the
  // EPUB's directory, if that checksum differs. With kLengthOnly the book is
  // open at once, with no step. False if it failed at once.
  [[nodiscard]] bool OpenBookOf(std::string_view path, const epub::BundleBook& book,
                                Check check = Check::kDirectory) noexcept;
  // Begins building, at `path`, the bundle of the open book, and rebuilds
  // whatever is there from nothing. The bundle records that the EPUB was
  // last written at `epubModified`, and that `madeBy` built it, as much of
  // `madeBy` as a bundle has room for. False if it failed at once. The
  // importer has the package that a bundle is built from only after
  // OpenBook(), and until a bundle of the book has been opened for adding
  // chapters. Without it, this is out of turn.
  [[nodiscard]] bool BeginBundle(std::string_view path, std::uint32_t epubModified, std::string_view madeBy) noexcept;
  // Begins opening the bundle at `path`, which belongs to the open book,
  // for adding chapters. The importer keeps `path` as a view, as OpenBook()
  // does, until CloseBundle() or Close(). False if it failed at once.
  [[nodiscard]] bool BeginAdding(std::string_view path) noexcept;
  // Adds chapters to `bundle`, which belongs to the open book and which the
  // caller has open through `file`, open for update, in place of opening the
  // bundle itself: what is left to do is to read the bundle's table of the
  // book's paths. The importer reads and writes the bundle through the caller's
  // objects until CloseBundle() or Close(), and closes neither of them. After
  // a read that the card failed, it opens `file` again at `path`, which it
  // keeps as a view until then; if that fails, `file` stays closed. Once a
  // chapter is committed, `bundle` is up to date and the caller can read it
  // again. After anything else, a failure or work abandoned, `bundle` may be
  // in the middle of a commit, and the caller must open it again. False if
  // the call is out of turn or either is not open.
  [[nodiscard]] bool BeginAddingTo(epub::Bundle& bundle, core::BlockFile& file, std::string_view path) noexcept;
  // Begins importing document `chapter` of the spine into the bundle that
  // is open for adding chapters, and committing it. It commits a spine item
  // that is no document, or that has no file, as such, without importing
  // it. False if it failed at once.
  //
  // With `start.characters`, it imports and commits only the start of the
  // chapter, where the chapter importer finds that worthwhile
  // (epub::ChapterImporter::StopAfter()): the record is then kStarted, and the
  // caller has the whole chapter imported later. The importer fills in the
  // document's length, and keeps `start.id` as a view until the chapter is
  // committed. StopAfter() asks for the same of the chapter being imported.
  [[nodiscard]] bool BeginChapter(std::size_t chapter, const epub::ChapterStart& start = {}) noexcept;
  void StopAfter(const epub::ChapterStart& start) noexcept;
  // Begins opening the bundle at `path` for reading. Call it only while no
  // bundle is open. False if it failed at once.
  [[nodiscard]] bool BeginReading(std::string_view path) noexcept;

  // Does the next piece of whatever was begun. Returns true if there is more
  // to do; false once the work is over, and then CurrentState() reports
  // whether it succeeded.
  // An import ahead can also yield between events in a parser batch.
  [[nodiscard]] bool Step(const core::Deadline* deadline = nullptr) noexcept;

  // Closes the bundle and abandons whatever work was under way on it; the
  // book stays open.
  void CloseBundle() noexcept;
  // Closes everything, and abandons whatever work was under way.
  void Close() noexcept;

  State CurrentState() const noexcept { return state_; }
  // What failed, and the name of the status of the part that failed ("no
  // container"); kNone and "" while nothing has failed.
  Failure Failed() const noexcept { return failure_; }
  const char* FailedStatus() const noexcept { return failedStatus_; }
  // Whether what failed was creating the bundle, or a write to it, that the
  // card had no room for. The statuses of the parts that write the bundle do
  // not tell a full card from any other failed write, and the caller can tell
  // the reader what to do about a full one.
  bool CardFull() const noexcept { return cardFull_; }
  // Whether the package, the paths or the workspace's picture-size reader ran out
  // of memory. Trying again with the same memory fails the same way,
  // and the caller can tell the reader that the book is too large for the
  // device.
  bool OutOfMemory() const noexcept { return outOfMemory_; }

  // For the open book: its package, once OpenBook() has read it, which forgets
  // the book's files once a bundle is open for adding chapters; what the bundle builder
  // built, once it has built it; and the open bundle, for adding chapters
  // or reading, which is the caller's after BeginAddingTo().
  const epub::Package& Package() const noexcept { return package_; }
  const epub::BookBundler& Bundler() const noexcept { return bundler_; }
  epub::Bundle& Bundle() noexcept { return *bundleUsed_; }
  core::BlockFile& BundleFile() noexcept { return *bundleFileUsed_; }
  // A page of memory, of the bundle's page size, that the importer does not
  // use while a bundle is open for reading. The caller can read the bundle
  // into it.
  std::span<std::uint8_t> SparePage() noexcept { return records_; }
  // The memory in which the chapter importer holds the characters of the
  // chapter it is importing (epub/segment.h, the page of characters). The
  // importer does not use it while no chapter is being imported, so the
  // caller can gather a book's characters in it: kCharacterSetBytes.
  std::span<std::uint8_t> SpareCharacters() noexcept { return BytesOf(characters_); }

  // The uncompressed size recorded in the spine, including for a refused document.
  std::uint32_t DocumentBytes() const noexcept { return documentBytes_; }

  // For the chapter imported last, or being imported: its record, once the
  // importer commits it or begins to; whether the chapter importer received
  // a document for it; and how many steps the chapter importer took over it,
  // counting only the import that it finished. ChapterBegunAgain() returns
  // whether the importer began the chapter again because the card failed a
  // read.
  const epub::BundleChapter& Record() const noexcept { return record_; }
  // After a commit, the ZIP window is idle until the next document begins.
  std::span<std::byte> AfterCommit() noexcept {
    return state_ == State::kAdding ? std::as_writable_bytes(BytesOf(window_)) : std::span<std::byte>{};
  }
  bool HadDocument() const noexcept { return hadDocument_; }
  std::uint32_t ChapterSteps() const noexcept { return chapterSteps_; }
  bool ChapterBegunAgain() const noexcept { return begunAgain_; }
  // The chapter importer, the parser, the table of the book's rules and the
  // code that finds a document's style sheets, for the use they report.
  const epub::ChapterImporter& Importer() const noexcept { return importer_; }
  // Inspect only between chapters. The worker can own it during an import.
  const epub::XmlParser& Parser() const noexcept { return xml_; }
  const epub::CssRules& Rules() const noexcept { return rules_; }
  const epub::DocumentSheets& Sheets() const noexcept { return sheets_; }

 private:
  void Fail(Failure failure, const char* status) noexcept;
  // Fail() with kCardNotRead, and how storage failed.
  void FailForCard() noexcept;
  // Fail() with `failure`, unless the card failed a read of the EPUB: then that
  // is what failed, whatever the code that was reading made of it.
  void FailBook(Failure failure, const char* status) noexcept;
  // Opens again each of the files that storage has failed a call on. Fails
  // with kCardNotRead, and returns false, if one cannot be opened.
  bool OpenFailedAgain() noexcept;
  // Begins committing record_ as the chapter being imported.
  bool BeginCommit() noexcept;
  // Begins the chapter importer on the document of the chapter being
  // imported.
  bool BeginDocument() noexcept;
  // How many reads of the EPUB and of the bundle storage has failed since
  // their files were opened.
  std::uint32_t FailedReads() const noexcept;
  // Closes whatever was open, then opens the EPUB at `path` twice and reads
  // its ZIP directory. False if it failed.
  bool OpenFiles(std::string_view path) noexcept;
  // The open EPUB is the one asked for, and nothing more of it is read yet.
  void HaveBook() noexcept;
  // One step of each piece of work.
  bool SumDirectory() noexcept;
  bool ReadPackage() noexcept;
  // Fail() with kNotAddedTo, unless the card failed a read of the bundle: then
  // that is what failed.
  void FailToAdd(epub::BundleStatus status) noexcept;
  // Once the bundle in use is open: has the package forget the book's files,
  // so that the table of rules and the chapter importer can use its memory,
  // reads the book's language, and begins reading the book's paths, unless it
  // has them already. False if that is all, or if it failed.
  bool BeginPaths() noexcept;
  bool ReadPaths() noexcept;
  void ForgetPaths() noexcept;
  bool MakeBundle() noexcept;
  bool OpenBundle() noexcept;
  // Once the bundle in use is open for adding chapters, and the book's paths
  // are kept: opens pictures through that bundle, and forgets the sheets of any
  // book before.
  void BeginAddingChapters() noexcept;
  bool Import(const core::Deadline* deadline) noexcept;
  bool Commit() noexcept;

  // A piece of memory that the importer allocates separately.
  // Each piece comes from its assigned region or, outside the workspace,
  // from a separate heap allocation. The caller checks HasMemory() before
  // using the importer.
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
  // A piece whose size the budget sets, known only when the importer is
  // constructed. Allocates `words` to hold it, in words of eight bytes so
  // that it is aligned as a Piece is, and returns the bytes; returns none
  // where the allocation failed.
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
  epub::ChapterStart start_;  // How much of it to import.
  epub::BundleChapter record_;
  std::uint32_t documentBytes_ = 0;
  bool hadDocument_ = false;
  std::uint32_t chapterSteps_ = 0;
  std::uint32_t failedReads_ = 0;  // FailedReads() when the chapter's import began.
  bool begunAgain_ = false;        // The importer began the chapter again after the card failed a read.

#ifdef BN_IMPORT_JOBS
  bool waiting_ = false;
  bool readingAhead_ = false;
  bool replay_ = false;
#endif

  // Aligned, and a multiple of four bytes long, so that a device's card
  // driver uses them as they are. The importer opens the book twice, once
  // for its directory and once for its entries, as epub/zip.h recommends.
  alignas(4) std::array<std::uint8_t, 4096> directoryBuffer_{};
  alignas(4) std::array<std::uint8_t, 4096> entriesBuffer_{};
  alignas(4) std::array<std::uint8_t, epub::kBundlePageBytes> bundleBuffer_{};
  // The page that the bundle builder works in, and then the code that opens
  // the bundle; and the page in which the builder gathers records.
  alignas(4) std::array<std::uint8_t, epub::kBundlePageBytes> page_{};
  alignas(4) std::array<std::uint8_t, epub::kBundlePageBytes> records_{};
  epub::MemoryBudget budget_;
  WorkspacePtr<Piece<core::Inflater::kWindowBytes>> window_;
  WorkspacePtr<std::uint64_t[]> xmlWords_;
  std::span<std::uint8_t> xmlMemory_;
  // The piece that the package reader and the table of rules share, the
  // part of it that the table of rules uses, and the piece that holds the
  // book's paths once a bundle is open for adding chapters. Until then, the
  // package reader also has the chapter importer's piece (`work_`).
  WorkspacePtr<std::uint64_t[]> sharedWords_;
  std::span<std::uint8_t> sharedMemory_;
  std::span<std::uint8_t> rulesMemory_;
  WorkspaceRegion* pathSpace_;
  WorkspacePtr<std::uint64_t[]> pathWords_;
  // The bundle's table of the book's paths, in `pathWords_`, how many of its
  // bytes have been read, and their checksum.
  std::span<std::uint8_t> pathTable_;
  std::size_t pathsRead_ = 0;
  std::uint32_t pathsSum_ = 0;
  // The book's language, as its bundle records it.
  std::array<std::uint8_t, epub::kSegmentMostLanguage> languageRoom_{};
  std::string_view language_;
  std::array<char, epub::DocumentSheets::kNamesBytes> names_{};
  std::array<std::uint8_t, epub::DocumentSheets::kStyleBytes> style_{};
  WorkspacePtr<Piece<epub::ChapterImporter::kWorkBytes>> work_;
  WorkspacePtr<Piece<epub::kCharacterSetBytes>> characters_;

  // The paths of the EPUB and of the bundle in use, which the caller keeps.
  std::string_view epubPath_;
  std::string_view bundlePath_;
  core::BlockFile directoryFile_;
  core::BlockFile entriesFile_;
  epub::ZipArchive archive_;
  // The code that computes the checksum of the EPUB's directory, for
  // OpenBookOf(), and the checksum that the bundle records.
  epub::ZipDirectorySum sum_;
  std::uint32_t directoryChecksum_ = 0;
  epub::ZipEntryReader entryReader_;
  epub::ZipBookFiles files_;
  epub::XmlParser xml_;
  epub::Package package_;
  epub::BookPaths paths_;  // Which chapter a link leads to, and which picture a file is, for the importer.
  // The book's pictures, for the importer, as the table of the bundle that
  // chapters are added to lists them; made when the bundle is open for
  // adding chapters.
  std::optional<epub::BundlePictures> pictures_;
  // A sizer for the whole book. When the paths leave no room in the
  // workspace, Import() supplies a sizer for each illustrated chapter.
  WorkspacePtr<draw::PictureSizes> sizer_;
  epub::BookBundler bundler_;
  // The importer's own bundle and its file, and the bundle and file that it
  // uses: its own, or the caller's after BeginAddingTo().
  core::BlockFile bundleFile_;
  epub::Bundle bundle_;
  epub::Bundle* bundleUsed_ = &bundle_;
  core::BlockFile* bundleFileUsed_ = &bundleFile_;
  epub::CssReader css_;
  epub::CssRules rules_;
  epub::DocumentSheets sheets_;
  epub::ChapterImporter importer_;
  std::optional<epub::ZipChapterDocument> document_;  // The document of the chapter being imported.
#ifdef BN_IMPORT_JOBS
  // Destroy before the entry reader and its window.
  std::unique_ptr<epub::XmlJobs> jobs_;
  void StopJobs() noexcept;
#endif
};

}  // namespace bn::reader
