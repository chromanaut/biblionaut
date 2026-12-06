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

// Imports the books on a device's card, to find out on the device what
// importing costs there and whether it comes to what the desktop's does:
// every EPUB under /books is made a bundle (epub/bundle.h) in a folder of
// the card, and every chapter of it imported (epub/chapter_import.h). It
// is the only check that writes books' worth to the card.
//
// The books are found as the book check finds them: in /books and in each
// folder of it, one level down and no further; or in the top directory
// and its folders, if there is no /books or no book there. For each:
//
//   1. the file is opened as a reader would open it, and its package read
//      (epub/package.h);
//   2. its bundle is made (epub/book_bundle.h): the book's strings, its
//      spine, its pictures and its table of contents, in a file named for
//      the book, in the folder the check was given. A bundle of that name
//      already there is made again from nothing;
//   3. the bundle is opened to be added to, and each document of the spine
//      imported and committed, in order;
//   4. the bundle is closed, opened again as something that only reads it
//      would, and read back: its four tables against their checksums, every
//      chapter's record, and then every byte of it after its header page;
//   5. the characters its chapters use are gathered from their pages of
//      characters (epub/segment.h), and where the device has a fonts image,
//      set beside it (layout/font_coverage.h).
//
// A bundle is named for where its book is under the directory the books
// were looked for in, with a '-' for each '/' and ".bundle" for ".epub":
// /books/core/a.epub is core-a.bundle.
//
// What it says of each book is what `bn-bundle figures` says of a bundle
// made on a computer by `bn-bundle make` and `bn-bundle import`, so that
// one can be set beside the other: how many documents, pictures and
// entries of the contents; of each chapter what became of it, its blocks
// and characters, the bytes of its segment, how many things were left out
// and the checksum of its directory; and two checksums, one of the
// chapters' records as they are in the file and one of all the bundle's
// bytes after its header page; and the characters its chapters use, and
// of those a page draws how many no face of the device's fonts image has,
// as `bn-bundle figures --fonts` says them of the same image. (The header
// page says when the EPUB was last written, which a card and a computer do
// not say alike, and what made the bundle.) The parser, the package reader and the table of a
// book's rules are given what the device's budget gives them
// (epub/memory_budget.h), as `bn-bundle` gives them when BN_DEVICE names
// the device, so that a document refused for want of memory is refused in
// both.
//
// And what only a device can say: how long each part took, and of that
// how long the card took reading, writing and syncing; the chapter that
// took longest; the longest step of the importer; and how much of the
// parser's memory, of the table of rules and of the package reader's
// memory the book used.
//
// A document that is cut short or refused is the book's own affair, as it
// is in `bn-bundle import`, and no failure of the check. A book fails if
// it cannot be opened, its bundle made, a chapter committed, or the bundle
// read back as it was written; a book that fails leaves no bundle behind.
//
// It works for about kSliceUs each Tick() and then lets the application
// carry on, as the other checks do. A step is one call into what is being
// checked (a step of the package reader, of the bundle's maker, of the
// importer, of a commit; a read of the bundle; a chapter's characters read,
// or a row of them looked for in a face), or one line of what was found,
// after which the turn ends, so that the serial line is not given more
// than it holds.
//
// It imports with reader::BookImporter (reader/book_importer.h), whose
// steps are its steps, and which it reads each bundle back through; and it
// gathers a book's characters in the importer's memory for a chapter's,
// which is idle then.
//
// Used by one task. It is the importer and 4 KB more: 176 KB on a device
// without PSRAM, and more with a larger budget; too big for a stack.
class ImportCheck final : public DeviceCheck {
 public:
  enum class State : std::uint8_t {
    kIdle,  // Never run.
    kRunning,
    kPassed,  // Every book found was imported, and its bundle read back as written; and there was one.
    kFailed,
  };

  // Where the bundles are made, unless the check is told another folder;
  // and the longest name a folder it is told may have.
  static constexpr std::string_view kFolder = "/imported";
  static constexpr std::size_t kMostFolder = 64;
  // How long one Tick() works for before it lets go.
  static constexpr std::uint64_t kSliceUs = 20'000;
  // How many chapters' records are read back at one step, and how much of
  // the bundle.
  static constexpr std::size_t kRecordsPerStep = 16;
  static constexpr std::size_t kReadBackBytes = epub::kBundlePageBytes;
  // What a bundle made here says made it.
  static constexpr std::string_view kMadeBy = "import check";

  // What a part of the work cost: all the time it took, and of that the
  // card's, reading (and opening, and whatever else is not writing),
  // writing and syncing.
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

  // What a book came to; or all of them together (the checksums are of
  // the last book only).
  struct Figures {
    // As the bundle's header page has them.
    std::uint32_t documents = 0;
    std::uint32_t pictures = 0;
    std::uint32_t contents = 0;
    std::uint16_t amiss = 0;
    std::uint32_t packageChecksum = 0;
    std::uint32_t directoryChecksum = 0;
    // The chapters, by what became of each (epub::ChapterState is the
    // place in this), and what those imported hold.
    std::array<std::uint32_t, 5> states{};
    std::uint64_t blocks = 0;
    std::uint64_t characters = 0;
    std::uint64_t leftOut = 0;
    std::uint64_t dropped = 0;  // Blocks that begin with a dropped capital.
    std::uint64_t segmentBytes = 0;
    std::uint64_t steps = 0;  // Of the importer.
    // Pictures the chapters wrote: all, those that are none of the book's,
    // and those that stand by themselves.
    std::uint64_t picturesWritten = 0;
    std::uint64_t picturesUnknown = 0;
    std::uint64_t picturesAlone = 0;
    std::uint64_t picturesSized = 0;  // Of those in the chapters' directories, those with a size.
    // The bundle, once it is whole: how long it is, the checksum of its
    // chapters' records and the checksum of all of it after its header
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
    // The most of its memory the parser used for a document, and what the
    // table of rules, the names of the sheets and the package reader took.
    std::uint32_t parserBytes = 0;
    std::uint32_t rulesBytes = 0;
    std::uint32_t rulesLeftOut = 0;  // Rules the table had no room for.
    std::uint32_t namesBytes = 0;
    std::uint32_t packageBytes = 0;
  };

  // `folder` is where the bundles are made; kFolder if it is empty or
  // longer than kMostFolder. `budget` is what the XML parser, the package
  // reader and the table of a book's rules are given: the device's. `fonts`
  // is the device's fonts image, which may be none, or empty: a book's
  // characters are then said with nothing of what a face lacks. It is the
  // caller's, and outlasts this.
  ImportCheck(core::Storage& storage, core::Clock& clock, core::TraceStream& stream, std::string_view folder = kFolder,
              const epub::MemoryBudget& budget = epub::kBudgetWithoutPsram, core::ByteMap* fonts = nullptr) noexcept;

  ImportCheck(const ImportCheck&) = delete;
  ImportCheck& operator=(const ImportCheck&) = delete;
  ~ImportCheck() override = default;

  // Whether it has the memory its importer takes from the heap besides
  // itself, in pieces of 32 KB at the most without PSRAM: without it, it is
  // not to be run.
  bool HasMemory() const noexcept { return importer_.HasMemory(); }

  // Starts a run from the beginning, unless one is under way.
  void Begin() noexcept override;

  // Does the next pieces of a run, if one is under way.
  void Tick() noexcept override;

  bool Working() const noexcept override { return state_ == State::kRunning; }

  State CurrentState() const noexcept { return state_; }

  // Of the last run, or of the one under way so far: how many books were
  // found, and how many of them failed;
  std::uint32_t Books() const noexcept { return books_; }
  std::uint32_t FailedBooks() const noexcept { return failedBooks_; }
  // the book done last, or in hand; and all of those that did not fail,
  // together.
  const Figures& LastBook() const noexcept { return book_; }
  const Figures& Totals() const noexcept { return totals_; }
  // Where the bundles are made.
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

  // The part of the book's cost a step is counted in, or null.
  Cost* CostOf(Step step) noexcept;
  // Puts the path of the bundle of the book in hand into bundlePath_.
  // False if it would be longer than a path may be.
  bool NameBundle() noexcept;
  // The importer failed: the book in hand cannot be imported.
  void FailImporting() noexcept;
  // Takes what the chapter just imported came to.
  void TakeChapter() noexcept;
  // Puts line `index` of what the book in hand came to into `line`. False
  // if it has no such line.
  bool BookLine(std::size_t index, LogLine& line) const noexcept;
  // Looks in the top directory next, if that is not where it has just
  // looked; otherwise ends the run.
  void LookInTopDirectoryOrFinish() noexcept;
  // The book in hand cannot be imported: says so, takes away what was
  // made of its bundle, and goes on to the next.
  void FailBook(std::string_view why, std::string_view status) noexcept;
  // The run cannot go on at all.
  void Fail(std::string_view why, std::string_view status) noexcept;
  void EndBook() noexcept;
  void CloseBook() noexcept;
  void CloseListings() noexcept;
  void MoveTo(Step step) noexcept;
  void Finish() noexcept;
  std::string_view Path() const noexcept { return {path_.data(), pathLength_}; }
  std::string_view BundlePath() const noexcept { return {bundlePath_.data(), bundlePathLength_}; }

  StorageMeter meter_;
  core::Clock& clock_;
  core::TraceStream& stream_;
  std::array<char, kMostFolder> folder_{};
  std::size_t folderLength_ = 0;

  State state_ = State::kIdle;
  Step step_ = Step::kNone;
  std::size_t count_ = 0;  // Pieces done within the step.
  bool yield_ = false;     // The turn is to end after the step in hand.
  std::uint64_t longestStepUs_ = 0;
  Step longestStep_ = Step::kNone;
  std::uint32_t beganTrace_ = 0;
  std::uint32_t bookBeganTrace_ = 0;

  // The directories being listed: the one books are looked for in, and one
  // folder in it at a time.
  std::array<core::DirectoryHandle, 2> listings_{core::kNoDirectory, core::kNoDirectory};
  std::size_t depth_ = 0;  // Which of the two is being gone through.
  bool inTopDirectory_ = false;
  std::uint32_t foldersPassedOver_ = 0;  // Folders inside a folder, which are not looked in.
  // The path of the book in hand is its directory's, a '/', and its name.
  // Of that, what comes before a name found in each of the two.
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
  // Of the book in hand: whether its bundle's file has been made, how many
  // of its pictures are in the book and how many times its directory was
  // gone through for them.
  bool bundleMade_ = false;
  std::uint32_t picturesPresent_ = 0;
  std::uint32_t passes_ = 0;
  // The chapter in hand: its number, what it has cost, and of what the
  // importer made of it, its blocks that begin with a dropped capital and
  // its pictures.
  std::uint32_t chapter_ = 0;
  Cost chapterCost_;
  std::uint32_t chapterDropped_ = 0;
  std::uint32_t chapterPictures_ = 0;
  std::uint32_t chapterPicturesUnknown_ = 0;
  std::uint32_t chapterPicturesAlone_ = 0;
  std::uint32_t chapterPicturesSized_ = 0;
  // The checksum of the records as they were committed, to set beside
  // that of the records read back.
  std::uint32_t committedChecksum_ = 0;
  // Reading back: which table, which record, and where in the file.
  std::size_t table_ = 0;
  std::uint32_t readBackAt_ = 0;
  // The characters the book's chapters use: which chapter's are being
  // read, and how far that has got; what they came to, and what was found
  // of them in the fonts image.
  enum class Characters : std::uint8_t { kRecord, kOpen, kRead };
  std::size_t charactersChapter_ = 0;
  Characters charactersStage_ = Characters::kRecord;
  layout::CharactersFound found_;

  // What imports the books, through the meter, and opens each bundle again
  // to be read back.
  BookImporter importer_;
  // The device's fonts image, if it has one that opens; the book's
  // characters, in the importer's memory for a chapter's, and what reads
  // them from a chapter's segment (in the importer's spare page) and looks
  // for them in the image.
  core::ByteMap* fontMap_ = nullptr;
  draw::FontImage fonts_;
  bool hasFonts_ = false;
  epub::CharacterSet characters_;
  epub::SegmentReader segment_;
  layout::FontCoverage coverage_;
};

}  // namespace bn::reader
