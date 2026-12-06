#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>
#include <optional>
#include <span>
#include <string_view>

#include "core/block_file.h"
#include "core/inflate.h"
#include "core/storage.h"
#include "draw/picture_size.h"
#include "epub/book_bundle.h"
#include "epub/book_files.h"
#include "epub/bundle.h"
#include "epub/chapter_import.h"
#include "epub/css.h"
#include "epub/css_rules.h"
#include "epub/document_sheets.h"
#include "epub/memory_budget.h"
#include "epub/package.h"
#include "epub/xml.h"
#include "epub/zip.h"

namespace bn::reader {

// Imports a book on the device: makes the bundle of an EPUB (epub/bundle.h,
// epub/book_bundle.h), and imports the documents of its spine into it as
// chapters (epub/chapter_import.h), one at a time and in whatever order
// they are asked for. It is what the import check imports with
// (reader/import_check.h), and what a reader that imports its own books
// would.
//
// The work is done a piece at a time, as the readers it drives do theirs:
// each piece is begun, and then Step() is called until it says there is no
// more. In the order they are done:
//
//   OpenBook()      the EPUB opened, and its package read
//   OpenBookOf()    the same, if it is the EPUB a bundle was made of
//   BeginBundle()   its bundle made; the bundle's file is closed once it is
//   BeginAdding()   a bundle of the book opened to be added to
//   BeginChapter()  a document of its spine imported, and committed
//   BeginReading()  a bundle opened as something that only reads it would
//   CloseBundle()   the bundle closed, the book staying open
//   Close()         all of it closed
//
// A bundle may be added to whether it was made a moment ago or long
// before, but it has to be of the book that is open. OpenBookOf() opens an
// EPUB only if it is the one a bundle says it was made of: as long as the
// bundle says, and with the checksum of its ZIP directory the bundle says
// (epub::ZipDirectorySum), which is summed first, a step at a time.
//
// A step is one call into one of the readers: a step of the package reader,
// of the bundle's maker, of opening the bundle, of the chapter importer or
// of a commit. Whoever drives it may let go between any two, and may give
// it all up between any two (Close()): the bundle keeps every chapter
// committed before, and a chapter whose commit was given up is committed or
// is not, as when the power goes (epub/bundle.h).
//
// The parser, the package reader and the table of a book's rules are given
// what the budget it is made with gives them (epub/memory_budget.h). It
// does all it does to the card through the storage it is given.
//
// Used by one task. Without PSRAM it is 173 KB, and more with a larger
// budget: 39 KB itself, most of it the pages a book's files and its bundle
// are read and written through; and 134 KB it takes from the heap by
// itself, in pieces none larger than 32 KB, so that the heap need give no
// block larger than it: the inflater's window, the parser's memory, the
// package reader's, the table of rules, what the chapter importer works in
// and what it keeps a chapter's characters in. What reads pictures' sizes
// is 20 KB more, apart from it too.
class BookImporter {
 public:
  // What it is doing, or has open.
  enum class State : std::uint8_t {
    kNothing,         // No book is open.
    kSumming,         // A book is being opened: its ZIP directory summed,
    kReadingPackage,  // and its package read.
    kBookOpen,        // A book is open, and no bundle.
    kMakingBundle,    // Its bundle is being made.
    kOpeningToAdd,    // A bundle is being opened to be added to,
    kAdding,          // and is open, to be added to.
    kImporting,       // A chapter is being imported,
    kCommitting,      // or committed.
    kOpeningToRead,   // A bundle is being opened to be read,
    kReading,         // and is open, to be read.
    kFailed,          // Something failed: Failed() says what.
  };

  // What failed.
  enum class Failure : std::uint8_t {
    kNone,
    kOutOfTurn,         // Something was asked of it that is not to be asked now.
    kBookNotOpened,     // The EPUB's file.
    kNotZip,            // The EPUB is not a ZIP file that can be read.
    kPackage,           // Its package.
    kBundleNotCreated,  // The bundle's file: nothing of it was made.
    kBundleNotMade,     // The bundle, whose file was made.
    kNotAddedTo,        // The bundle, opened to be added to.
    kSpine,             // The bundle's record of a document of the spine.
    kNotImported,       // A chapter, which the importer could not go on with.
    kNotCommitted,      // A chapter's commit.
    kNotRead,           // The bundle, opened to be read.
    kNotTheBook,        // The EPUB, which is not the one the bundle was made of.
  };

  // What failed, as the import check says it: "its package cannot be read".
  static const char* FailureName(Failure failure) noexcept;

  // `storage` has the card; `budget` is the device's.
  BookImporter(core::Storage& storage, const epub::MemoryBudget& budget) noexcept;

  BookImporter(const BookImporter&) = delete;
  BookImporter& operator=(const BookImporter&) = delete;
  ~BookImporter() = default;

  // Whether it has the memory it takes from the heap besides itself: without
  // it, it is not to be used.
  bool HasMemory() const noexcept {
    return window_ && !xmlMemory_.empty() && !packageMemory_.empty() && !rulesMemory_.empty() && work_ && characters_;
  }
  const epub::MemoryBudget& Budget() const noexcept { return budget_; }

  // Opens the EPUB at `path`, and begins reading its package; whatever was
  // open is closed first. False if it failed at once.
  [[nodiscard]] bool OpenBook(std::string_view path) noexcept;
  // Opens the EPUB at `path` as OpenBook() does, if it is the one `book`
  // says a bundle was made of: it fails kNotTheBook if it is not as long,
  // and once its directory is summed if that has another checksum. False
  // if it failed at once.
  [[nodiscard]] bool OpenBookOf(std::string_view path, const epub::BundleBook& book) noexcept;
  // Begins making the bundle of the book that is open, at `path`: whatever
  // is there is made again from nothing. The bundle says the EPUB was last
  // written at `epubModified`, and that `madeBy` made it, as much of it as
  // a bundle has room for. False if it failed at once.
  [[nodiscard]] bool BeginBundle(std::string_view path, std::uint32_t epubModified, std::string_view madeBy) noexcept;
  // Begins opening the bundle at `path`, of the book that is open, to be
  // added to. False if it failed at once.
  [[nodiscard]] bool BeginAdding(std::string_view path) noexcept;
  // Begins importing the document `chapter` of the spine of the bundle
  // that is open to be added to, and committing it; a document that is
  // none, or has no file, is committed as such and not imported. False if
  // it failed at once.
  [[nodiscard]] bool BeginChapter(std::size_t chapter) noexcept;
  // Begins opening the bundle at `path` to be read, while no bundle is open.
  // False if it failed at once.
  [[nodiscard]] bool BeginReading(std::string_view path) noexcept;

  // Does the next piece of whatever was begun. True if there is more to do;
  // false once it is over, and then CurrentState() says whether it ended well.
  [[nodiscard]] bool Step() noexcept;

  // Closes the bundle, giving up whatever was being done with it; the book
  // stays open.
  void CloseBundle() noexcept;
  // Closes everything, giving up whatever was under way.
  void Close() noexcept;

  State CurrentState() const noexcept { return state_; }
  // What failed, and the status of what it failed in, by name ("no
  // container"); kNone and "" while nothing has.
  Failure Failed() const noexcept { return failure_; }
  const char* FailedStatus() const noexcept { return failedStatus_; }

  // Of the book that is open: its package, once read; what its bundle's
  // maker made, once it has; and the bundle open, to be added to or read.
  const epub::Package& Package() const noexcept { return package_; }
  const epub::BookBundler& Bundler() const noexcept { return bundler_; }
  epub::Bundle& Bundle() noexcept { return bundle_; }
  core::BlockFile& BundleFile() noexcept { return bundleFile_; }
  // A page of memory, the bundle's size of one, that nothing of the
  // importer's uses while a bundle is open to be read: for the caller to
  // read the bundle into.
  std::span<std::uint8_t> SparePage() noexcept { return records_; }
  // The memory the chapter importer keeps the characters of the chapter in
  // hand in (epub/segment.h, the page of characters), which nothing of the
  // importer's uses while no chapter is being imported: for the caller to
  // gather a book's characters in, kCharacterSetBytes.
  std::span<std::uint8_t> SpareCharacters() noexcept { return BytesOf(characters_); }

  // Of the chapter imported last, or in hand: its record, once it is
  // committed or is being; whether the importer was given a document of
  // it; and how many steps of the importer's it took.
  const epub::BundleChapter& Record() const noexcept { return record_; }
  bool HadDocument() const noexcept { return hadDocument_; }
  std::uint32_t ChapterSteps() const noexcept { return chapterSteps_; }
  // What imported it, the parser, the table of the book's rules and what
  // finds a document's sheets, for what they say they used.
  const epub::ChapterImporter& Importer() const noexcept { return importer_; }
  const epub::XmlParser& Parser() const noexcept { return xml_; }
  const epub::CssRules& Rules() const noexcept { return rules_; }
  const epub::DocumentSheets& Sheets() const noexcept { return sheets_; }

 private:
  void Fail(Failure failure, const char* status) noexcept;
  // Begins committing record_ as the chapter in hand.
  bool BeginCommit() noexcept;
  // Opens the EPUB at `path` twice and reads its ZIP directory, whatever
  // was open closed first. False if it failed.
  bool OpenFiles(std::string_view path) noexcept;
  // Begins reading the package of the EPUB open.
  bool BeginPackage() noexcept;
  // The step taken in each thing being done.
  bool SumDirectory() noexcept;
  bool ReadPackage() noexcept;
  bool MakeBundle() noexcept;
  bool OpenBundle() noexcept;
  bool Import() noexcept;
  bool Commit() noexcept;

  // A piece of memory it takes from the heap by itself: the larger ones
  // are had so, apart from it, so that the device's heap need give no block
  // larger than the largest of them. Empty where it could not be had, and
  // then it is not to be used (HasMemory()).
  template <std::size_t Bytes>
  struct alignas(8) Piece {
    std::array<std::uint8_t, Bytes> bytes{};
  };
  template <std::size_t Bytes>
  static std::unique_ptr<Piece<Bytes>> Take() noexcept {
    return std::unique_ptr<Piece<Bytes>>(new (std::nothrow) Piece<Bytes>());
  }
  template <std::size_t Bytes>
  static std::span<std::uint8_t> BytesOf(const std::unique_ptr<Piece<Bytes>>& piece) noexcept {
    return piece ? std::span<std::uint8_t>(piece->bytes) : std::span<std::uint8_t>();
  }
  // A piece whose size is the budget's, known only as the importer is made:
  // `words` is made to hold it, in words of eight bytes so that it is
  // aligned as a Piece is, and the bytes are given; none where they could
  // not be had.
  static std::span<std::uint8_t> TakeBytes(std::unique_ptr<std::uint64_t[]>& words, std::size_t bytes) noexcept;

  core::Storage& storage_;
  State state_ = State::kNothing;
  bool bookOpen_ = false;
  Failure failure_ = Failure::kNone;
  const char* failedStatus_ = "";

  std::size_t chapter_ = 0;
  epub::BundleChapter record_;
  bool hadDocument_ = false;
  std::uint32_t chapterSteps_ = 0;

  // Aligned, and a multiple of four long, so that a device's card driver
  // takes them as they are. The book is open twice, once for its directory
  // and once for its entries, as epub/zip.h advises.
  alignas(4) std::array<std::uint8_t, 4096> directoryBuffer_{};
  alignas(4) std::array<std::uint8_t, 4096> entriesBuffer_{};
  alignas(4) std::array<std::uint8_t, epub::kBundlePageBytes> bundleBuffer_{};
  // The page the bundle's maker works in, and then whatever opens the
  // bundle; and the page the maker gathers records in.
  alignas(4) std::array<std::uint8_t, epub::kBundlePageBytes> page_{};
  alignas(4) std::array<std::uint8_t, epub::kBundlePageBytes> records_{};
  epub::MemoryBudget budget_;
  std::unique_ptr<Piece<core::Inflater::kWindowBytes>> window_;
  std::unique_ptr<std::uint64_t[]> xmlWords_;
  std::span<std::uint8_t> xmlMemory_;
  std::unique_ptr<std::uint64_t[]> packageWords_;
  std::span<std::uint8_t> packageMemory_;
  std::unique_ptr<std::uint64_t[]> rulesWords_;
  std::span<std::uint8_t> rulesMemory_;
  std::array<char, epub::DocumentSheets::kNamesBytes> names_{};
  std::array<std::uint8_t, epub::DocumentSheets::kStyleBytes> style_{};
  std::unique_ptr<Piece<epub::ChapterImporter::kWorkBytes>> work_;
  std::unique_ptr<Piece<epub::kCharacterSetBytes>> characters_;

  core::BlockFile directoryFile_;
  core::BlockFile entriesFile_;
  epub::ZipArchive archive_;
  // What sums its directory, for OpenBookOf(), and the checksum the bundle
  // says it has.
  epub::ZipDirectorySum sum_;
  std::uint32_t directoryChecksum_ = 0;
  epub::ZipEntryReader entryReader_;
  epub::ZipBookFiles files_;
  epub::XmlParser xml_;
  epub::Package package_;
  epub::PackageChapters chapters_;  // Which chapter a link leads to, for the importer.
  epub::BundlePictures pictures_;   // The book's, for the importer,
  // and what reads their sizes: 20 KB of its own on the heap, apart from
  // the importer, so that it takes no larger a block than it must. None if
  // it could not be had, and then no size is read.
  std::unique_ptr<draw::PictureSizes> sizer_;
  epub::BookBundler bundler_;
  core::BlockFile bundleFile_;
  epub::Bundle bundle_;
  epub::CssReader css_;
  epub::CssRules rules_;
  epub::DocumentSheets sheets_;
  epub::ChapterImporter importer_;
  std::optional<epub::ZipChapterDocument> document_;  // The document of the chapter in hand.
};

}  // namespace bn::reader
