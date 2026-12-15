#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "core/byte_map.h"
#include "core/clock.h"
#include "core/storage.h"
#include "core/trace_stream.h"
#include "draw/font.h"
#include "epub/bundle.h"
#include "epub/character_set.h"
#include "epub/memory_budget.h"
#include "epub/segment.h"
#include "layout/font_coverage.h"
#include "reader/book_importer.h"
#include "reader/device_check.h"
#include "reader/storage_meter.h"

namespace bn::reader {
class LogLine;
}  // namespace bn::reader

namespace bn::checks {

// Imports the books on a device's card, to find out on the device what
// importing costs there and whether it produces what the desktop's
// importing does. The check builds a bundle (epub/bundle.h) for every EPUB
// under /books, in a folder of the card, and imports every chapter of it
// (epub/chapter_import.h). It is the only check that writes books' worth
// of data to the card.
//
// The check finds the books as the book check finds them: in /books and in
// each folder in it, one level down and no further, or in the top
// directory and its folders if there is no /books or no book in it. For
// each book, the check:
//
//   1. opens the file as a reader would open it, and reads its package
//      (epub/package.h);
//   2. builds its bundle (epub/book_bundle.h): the book's strings, its
//      spine, its pictures and its table of contents, in a file named for
//      the book, in the folder the check was given. It rebuilds from
//      scratch a bundle of that name that is already there;
//   3. opens the bundle for adding, and imports and commits each document
//      of the spine, in order;
//   4. closes the bundle, opens it again as code that only reads it would,
//      and reads it back: its four tables against their checksums, every
//      chapter's record, and then every byte of it after its header page;
//   5. gathers the characters its chapters use from their pages of
//      characters (epub/segment.h), and where the device has a fonts image,
//      compares them with the image (layout/font_coverage.h).
//
// A bundle's name is the one the book viewer gives the bundle of the book's
// EPUB (reader/card_paths.h, BundleName()), so that with the reader's bundle
// folder as its folder, the check makes the bundles the viewer opens:
// /books/a.epub's bundle is a~xxxxxxxx.bundle.
//
// For each book, the check logs what `bn-bundle figures` prints for a
// bundle that `bn-bundle make` and `bn-bundle import` build on a computer,
// so that the two can be compared. That is: how many documents, pictures
// and entries of the contents the book has; for each chapter, its state,
// its blocks and characters, the bytes of its segment, how many things
// were left out, and the checksum of its directory; two checksums, one of
// the chapters' records as they are in the file and one of all the
// bundle's bytes after its header page; and the characters its chapters
// use, and how many of those that a page draws no face of the device's
// fonts image has, as `bn-bundle figures --fonts` reports them for the
// same image. (The header page records when the EPUB was last written,
// which a card and a computer do not report alike, and what built the
// bundle.) The check passes the parser, the package reader and the table of
// a book's rules the memory that the device's budget allots them
// (epub/memory_budget.h), as `bn-bundle` does when BN_DEVICE names the
// device, so that a document refused for lack of memory is refused in
// both.
//
// The check also logs what only a device can measure: how long each part
// took, and how much of that the card spent reading, writing and syncing;
// the chapter that took longest; the longest step of the importer; and how
// much of the parser's memory, of the table of rules and of the package
// reader's memory the book used.
//
// A document that is cut short or refused is a property of the book, as it
// is in `bn-bundle import`, and not a failure of the check. A book fails if
// the check cannot open it, build its bundle, commit a chapter, or read
// the bundle back as it was written. A book that fails leaves no bundle
// behind.
//
// The check works for about kSliceUs each Tick() and then returns to the
// application, as the other checks do. A step is one call into the code
// under test (a step of the package reader, of the bundler, of the
// importer or of a commit; a read of the bundle; reading a chapter's
// characters, or looking for a row of them in a face), or one line of what
// the check found, after which the turn ends, so that the check does not
// send the serial line more than it can hold.
//
// It imports with reader::BookImporter (reader/book_importer.h), whose
// steps are the check's steps, and reads each bundle back through the
// importer. It gathers a book's characters in the importer's memory for a
// chapter's characters, which is idle at that point.
//
// Used by one task. It is the importer and 4 KB more: 177 KB on a device
// without PSRAM, and more with a larger budget; too big for a stack.
class ImportCheck final : public reader::DeviceCheck {
 public:
  enum class State : std::uint8_t {
    kIdle,  // Never run.
    kRunning,
    kPassed,  // Every book found was imported and its bundle read back as written, and there was at least one.
    kFailed,
  };

  // Where the check builds the bundles, unless it is given another folder,
  // and the longest name that a given folder may have.
  static constexpr std::string_view kFolder = "/imported";
  static constexpr std::size_t kMostFolder = 64;
  // How long one Tick() works before it returns.
  static constexpr std::uint64_t kSliceUs = 20'000;
  // How many chapters' records the check reads back in one step, and how
  // much of the bundle.
  static constexpr std::size_t kRecordsPerStep = 16;
  static constexpr std::size_t kReadBackBytes = epub::kBundlePageBytes;
  // The maker that a bundle built here records.
  static constexpr std::string_view kMadeBy = "import check";

  // What a part of the work cost: the total time it took, and the card's
  // share of that, reading (and opening, and anything else that is not
  // writing), writing and syncing.
  struct Cost {
    std::uint64_t us = 0;
    std::uint32_t reads = 0;
    std::uint64_t readBytes = 0;
    std::uint64_t readUs = 0;
    std::uint32_t writes = 0;
    std::uint64_t writeBytes = 0;
    std::uint64_t writeUs = 0;
    std::uint32_t syncs = 0;
    std::uint64_t syncUs = 0;
  };

  // The figures for a book, or for all of them together (the checksums
  // are of the last book only).
  struct Figures {
    // As the bundle's header page records them.
    std::uint32_t documents = 0;
    std::uint32_t pictures = 0;
    std::uint32_t contents = 0;
    std::uint16_t amiss = 0;
    std::uint32_t packageChecksum = 0;
    std::uint32_t directoryChecksum = 0;
    // The chapters, counted by state (epub::ChapterState is the index into
    // this), and what the imported ones hold.
    std::array<std::uint32_t, 5> states{};
    std::uint64_t blocks = 0;
    std::uint64_t characters = 0;
    std::uint64_t leftOut = 0;
    std::uint64_t dropped = 0;  // Blocks that begin with a drop cap.
    std::uint64_t segmentBytes = 0;
    std::uint64_t steps = 0;  // Of the importer.
    // Pictures the chapters wrote: all of them, those that are not among
    // the book's pictures, and those that stand by themselves.
    std::uint64_t picturesWritten = 0;
    std::uint64_t picturesUnknown = 0;
    std::uint64_t picturesAlone = 0;
    std::uint64_t picturesSized = 0;  // Of those in the chapters' directories, those with a size.
    // The bundle, once it is complete: its length, the checksum of its
    // chapters' records, and the checksum of all of it after its header
    // page.
    std::uint64_t bundleBytes = 0;
    std::uint32_t recordsChecksum = 0;
    std::uint32_t bundleChecksum = 0;
    // What each part cost.
    Cost open;
    Cost make;
    Cost import;
    Cost readBack;
    // The chapter that took longest, and the longest step of the importer.
    std::uint64_t longestChapterUs = 0;
    std::uint32_t longestChapter = 0;
    std::uint64_t longestStepUs = 0;
    // The most memory the parser used for a document, and the memory that
    // the table of rules, the names of the sheets and the package reader
    // used.
    std::uint32_t parserBytes = 0;
    std::uint32_t rulesBytes = 0;
    std::uint32_t rulesLeftOut = 0;  // Rules the table had no room for.
    std::uint32_t namesBytes = 0;
    std::uint32_t packageBytes = 0;
  };

  // `folder` is where the check builds the bundles; the check uses kFolder
  // if `folder` is empty or longer than kMostFolder. `budget` is the memory
  // the check passes to the XML parser, the package reader and the table of a
  // book's rules: the device's budget. `fonts` is the device's fonts image,
  // which may be null or empty; the check then logs a book's characters
  // without what a face lacks. The caller owns the image, which outlives
  // the check.
  ImportCheck(core::Storage& storage, core::Clock& clock, core::TraceStream& stream, std::string_view folder = kFolder,
              const epub::MemoryBudget& budget = epub::kBudgetWithoutPsram, core::ByteMap* fonts = nullptr) noexcept;

  ImportCheck(const ImportCheck&) = delete;
  ImportCheck& operator=(const ImportCheck&) = delete;
  ~ImportCheck() override = default;

  // Whether the check has the memory that its importer allocates from the
  // heap besides itself, in blocks of at most 32 KB without PSRAM. Without
  // that memory, the check must not run.
  bool HasMemory() const noexcept { return importer_.HasMemory(); }

  // Starts a run from the beginning, unless one is under way.
  void Begin() noexcept override;

  // Does the next pieces of a run, if one is under way.
  void Tick() noexcept override;

  bool Working() const noexcept override { return state_ == State::kRunning; }

  State CurrentState() const noexcept { return state_; }

  // For the last run, or for the run under way so far: how many books the
  // check found, and how many of them failed;
  std::uint32_t Books() const noexcept { return books_; }
  std::uint32_t FailedBooks() const noexcept { return failedBooks_; }
  // the figures for the book it finished last, or the current one; and for
  // all the books that did not fail, together.
  const Figures& LastBook() const noexcept { return book_; }
  const Figures& Totals() const noexcept { return totals_; }
  // Where the check builds the bundles.
  std::string_view Folder() const noexcept { return {folder_.data(), folderLength_}; }
  // How long the longest step took, and what it was doing.
  std::uint64_t LongestStepUs() const noexcept { return longestStepUs_; }
  const char* LongestStepName() const noexcept;

 private:
  enum class Step : std::uint8_t {
    kNone,
    kMakeFolder,
    kOpenDirectory,
    kOpenFolder,
    kNextBook,
    kOpenBook,
    kReadPackage,
    kBeginBundle,
    kMakeBundle,
    kSayMade,
    kOpenBundle,
    kNextChapter,
    kImport,
    kCommit,
    kSayChapter,
    kReopen,
    kCheckTables,
    kReadRecords,
    kReadBack,
    kReadCharacters,
    kLookInFonts,
    kSayBook,
  };

  void DoStep() noexcept;
  void MakeFolder() noexcept;
  void OpenDirectory() noexcept;
  void OpenFolder() noexcept;
  void NextBook() noexcept;
  void OpenBook() noexcept;
  void ReadPackage() noexcept;
  void BeginBundle() noexcept;
  void MakeBundle() noexcept;
  void SayMade() noexcept;
  void OpenBundle() noexcept;
  void NextChapter() noexcept;
  void Import() noexcept;
  void Commit() noexcept;
  void SayChapter() noexcept;
  void Reopen() noexcept;
  void CheckTables() noexcept;
  void ReadRecords() noexcept;
  void ReadBack() noexcept;
  void ReadCharacters() noexcept;
  void LookInFonts() noexcept;
  void SayBook() noexcept;

  // The part of the book's cost that a step counts toward, or null.
  Cost* CostOf(Step step) noexcept;
  // Puts the path of the current book's bundle into bundlePath_. Returns
  // false if it would be longer than a path may be.
  bool NameBundle() noexcept;
  // When the importer has failed: the current book cannot be imported.
  void FailImporting() noexcept;
  // Records the figures for the chapter that was just imported.
  void TakeChapter() noexcept;
  // Puts line `index` of the current book's figures into `line`. Returns
  // false if there is no such line.
  bool BookLine(std::size_t index, reader::LogLine& line) const noexcept;
  // Looks in the top directory next, if that is not where it has just
  // looked; otherwise ends the run.
  void LookInTopDirectoryOrFinish() noexcept;
  // When the current book cannot be imported: logs that, removes whatever
  // the check has written of its bundle, and moves on to the next.
  void FailBook(std::string_view why, std::string_view status) noexcept;
  // When the run cannot continue at all.
  void Fail(std::string_view why, std::string_view status) noexcept;
  void EndBook() noexcept;
  void CloseBook() noexcept;
  void CloseListings() noexcept;
  void MoveTo(Step step) noexcept;
  void Finish() noexcept;
  std::string_view Path() const noexcept { return {path_.data(), pathLength_}; }
  std::string_view BundlePath() const noexcept { return {bundlePath_.data(), bundlePathLength_}; }

  reader::StorageMeter meter_;
  core::Clock& clock_;
  core::TraceStream& stream_;
  std::array<char, kMostFolder> folder_{};
  std::size_t folderLength_ = 0;

  State state_ = State::kIdle;
  Step step_ = Step::kNone;
  std::size_t count_ = 0;  // Pieces done within the step.
  bool yield_ = false;     // The turn ends after the current step.
  std::uint64_t longestStepUs_ = 0;
  Step longestStep_ = Step::kNone;
  std::uint32_t beganTrace_ = 0;
  std::uint32_t bookBeganTrace_ = 0;

  // The directories that the check is listing: the one it looks for books
  // in, and one folder in it at a time.
  std::array<core::DirectoryHandle, 2> listings_{core::kNoDirectory, core::kNoDirectory};
  std::size_t depth_ = 0;  // Which of the two the check is listing.
  bool inTopDirectory_ = false;
  std::uint32_t foldersPassedOver_ = 0;  // Folders inside a folder, which the check does not look in.
  // The path of the current book is its directory's path, a '/', and its
  // name. These are the lengths of the part before a name found in each of
  // the two directories.
  std::array<std::size_t, 2> prefixLengths_{};
  std::array<char, core::Storage::kMaxPath> path_{};
  std::size_t pathLength_ = 0;
  std::array<char, core::Storage::kMaxPath> bundlePath_{};
  std::size_t bundlePathLength_ = 0;
  std::uint32_t booksHere_ = 0;
  std::uint32_t bookSize_ = 0;
  std::uint32_t bookModified_ = 0;

  std::uint32_t books_ = 0;
  std::uint32_t failedBooks_ = 0;
  Figures totals_;
  Figures book_;
  // For the current book: whether its bundle's file has been created, how
  // many of its pictures are in the book, and how many passes through its
  // directory the bundler made to find them.
  bool bundleMade_ = false;
  std::uint32_t picturesPresent_ = 0;
  std::uint32_t passes_ = 0;
  // The current chapter: its number, what it has cost, and, from what the
  // importer produced for it, its blocks that begin with a drop cap and its
  // pictures.
  std::uint32_t chapter_ = 0;
  Cost chapterCost_;
  std::uint32_t chapterDropped_ = 0;
  std::uint32_t chapterPictures_ = 0;
  std::uint32_t chapterPicturesUnknown_ = 0;
  std::uint32_t chapterPicturesAlone_ = 0;
  std::uint32_t chapterPicturesSized_ = 0;
  // The checksum of the records as the check committed them, to compare
  // with the checksum of the records it reads back.
  std::uint32_t committedChecksum_ = 0;
  // Reading back: which table, which record, and where in the file.
  std::size_t table_ = 0;
  std::uint32_t readBackAt_ = 0;
  // The characters the book's chapters use: which chapter's characters the
  // check is reading, and how far it has got; the totals, and what the
  // check found of them in the fonts image.
  enum class Characters : std::uint8_t { kRecord, kOpen, kRead };
  std::size_t charactersChapter_ = 0;
  Characters charactersStage_ = Characters::kRecord;
  layout::CharactersFound found_;

  // What imports the books, through the meter, and opens each bundle again
  // so that the check can read it back.
  reader::BookImporter importer_;
  // The device's fonts image, if it has one that opens; the book's
  // characters, in the importer's memory for a chapter's characters; the
  // SegmentReader that reads them from a chapter's segment (in the
  // importer's spare page); and the FontCoverage that looks for them in the
  // image.
  core::ByteMap* fontMap_ = nullptr;
  draw::FontImage fonts_;
  bool hasFonts_ = false;
  epub::CharacterSet characters_;
  epub::SegmentReader segment_;
  layout::FontCoverage coverage_;
};

}  // namespace bn::checks
