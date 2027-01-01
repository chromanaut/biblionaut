#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "checks/book_walk.h"
#include "core/byte_map.h"
#include "core/clock.h"
#ifdef BN_IMPORT_JOBS
#include "core/job.h"
#endif
#include "app/device_check.h"
#include "books/book_importer.h"
#include "books/storage_meter.h"
#include "core/storage.h"
#include "core/trace_stream.h"
#include "draw/font.h"
#include "epub/bundle.h"
#include "epub/character_set.h"
#include "epub/memory_budget.h"
#include "epub/segment.h"
#include "layout/font_coverage.h"

namespace bn::core {
class LogLine;
}  // namespace bn::core

namespace bn::checks {

// Imports every book on the card, to show what an import costs on a device, and
// whether the device produces the same bundles as the desktop.
// docs/import-check.md describes the check, its output, and how to compare it
// with `bn-bundle`.
//
// The check writes one bundle for each EPUB to a folder on the card, and
// replaces a bundle that is already there. If the folder is the book viewer's,
// the viewer can open the bundles. If a book fails, the check removes what it
// wrote of the book's bundle.
//
// Each Tick() runs steps for about kSliceUs, or until the check has logged a
// line about a book or waits for the import worker. A step is one call into the
// code under test, or a small piece of the check's own work. A Tick() can
// overrun by the length of its last step.
//
// Used by one task. The object is too big for a stack, so allocate it on the
// heap. Its importer allocates more memory in the constructor. Call Begin()
// only if HasMemory() returns true.
class ImportCheck final : public reader::DeviceCheck {
 public:
  enum class State : std::uint8_t {
    kIdle,  // Never run.
    kRunning,
    kPassed,  // The card has a book, and the check imported every book and read its bundle back as written.
    kFailed,
  };

  // The default folder for the bundles, and the longest name that another
  // folder may have.
  static constexpr std::string_view kFolder = "/imported";
  static constexpr std::size_t kMostFolder = 64;
  // How long one Tick() works before it returns.
  static constexpr std::uint64_t kSliceUs = 20'000;
  // How many chapters' records, and how many bytes of the bundle, the check
  // reads back in one step.
  static constexpr std::size_t kRecordsPerStep = 16;
  static constexpr std::size_t kReadBackBytes = epub::kBundlePageBytes;
  // The name that a bundle from this check records as its maker.
  static constexpr std::string_view kMadeBy = "import check";

  // The cost of a part of the work. `us` is the whole time, and the other times
  // are the card's share of it. Reading includes opening files and everything
  // else that is not writing or syncing.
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

  // The figures of one book, or the totals of all books that did not fail. The
  // totals have no checksums.
  struct Figures {
    // From the first page of the bundle.
    std::uint32_t documents = 0;
    std::uint32_t pictures = 0;
    std::uint32_t contents = 0;
    std::uint16_t amiss = 0;
    std::uint32_t packageChecksum = 0;
    std::uint32_t directoryChecksum = 0;
    // The chapters in each state, by epub::ChapterState, and the contents of
    // the imported chapters.
    std::array<std::uint32_t, epub::kChapterStates> states{};
    std::uint64_t blocks = 0;
    std::uint64_t characters = 0;
    std::uint64_t leftOut = 0;
    std::uint64_t dropped = 0;  // Blocks that begin with a drop cap.
    std::uint64_t segmentBytes = 0;
    std::uint64_t steps = 0;  // The importer's steps.
    // The pictures that the chapters show: all of them, those that the book
    // does not have, and those that are not in a line of text.
    std::uint64_t picturesWritten = 0;
    std::uint64_t picturesUnknown = 0;
    std::uint64_t picturesAlone = 0;
    std::uint64_t picturesSized = 0;  // Pictures in the chapters' directories whose size the importer read.
    // The length of the finished bundle, the checksum of its chapters' records,
    // and the checksum of everything after its first page.
    std::uint64_t bundleBytes = 0;
    std::uint32_t recordsChecksum = 0;
    std::uint32_t bundleChecksum = 0;
    // The cost of each part.
    Cost open;
    Cost make;
    Cost import;
    Cost readBack;
    // The chapter that took longest, and the longest step of the importer.
    std::uint64_t longestChapterUs = 0;
    std::uint32_t longestChapter = 0;
    std::uint64_t longestStepUs = 0;
    // The most memory, in bytes, that the parser used for one document, and
    // that the table of style rules used.
    std::uint32_t parserBytes = 0;
    std::uint32_t rulesBytes = 0;
    // Rules that a chapter can use but that did not fit in the table.
    std::uint32_t rulesLeftOut = 0;
    // Chapters for which the importer kept only the rules that they can use,
    // because the table had no room for all of the book's rules.
    std::uint32_t rulesChosen = 0;
    // The most memory, in bytes, that the names of the style sheets used, and
    // that the package reader used.
    std::uint32_t namesBytes = 0;
    std::uint32_t packageBytes = 0;
  };

  // `folder` is the folder for the bundles. The check uses kFolder if `folder`
  // is empty or longer than kMostFolder. `budget` is the device's memory budget
  // for the XML parser, the package reader, and the table of rules. `fonts` is
  // the device's fonts image. If it is null or empty, the check does not
  // compare a book's characters with a font. `storage`, `clock`, `stream`, and
  // the fonts image must outlast the check.
  ImportCheck(core::Storage& storage, core::Clock& clock, core::TraceStream& stream, std::string_view folder = kFolder,
              const epub::MemoryBudget& budget = epub::kBudgetWithoutPsram, core::ByteMap* fonts = nullptr) noexcept;

  ImportCheck(const ImportCheck&) = delete;
  ImportCheck& operator=(const ImportCheck&) = delete;
  ~ImportCheck() override = default;

  // Returns whether the importer could allocate its memory.
  bool HasMemory() const noexcept { return importer_.HasMemory(); }
#ifdef BN_IMPORT_JOBS
  void UseJobs(core::JobExecutor& jobs) noexcept { importer_.UseJobs(jobs); }
#endif

  // Starts a run, unless one is active.
  void Begin() noexcept override;

  // Does the next steps of the run, if one is active.
  void Tick() noexcept override;

  bool Working() const noexcept override { return state_ == State::kRunning; }
  // Returns false after a turn that ended because the check logged a line. The
  // loop then pauses, which gives the serial line time to send it.
  bool WorkWaiting() const noexcept override { return Working() && !yield_ && !importer_.JobWillWake(); }

  State CurrentState() const noexcept { return state_; }

  // The number of books and the number of failures, for the current run or the
  // last one. A run that fails for another reason, such as a card with no book,
  // also adds a failure.
  std::uint32_t Books() const noexcept { return books_; }
  std::uint32_t FailedBooks() const noexcept { return failedBooks_; }
  // The figures of the current book, or of the last one.
  const Figures& LastBook() const noexcept { return book_; }
  const Figures& Totals() const noexcept { return totals_; }
  // The folder for the bundles.
  std::string_view Folder() const noexcept { return {folder_.data(), folderLength_}; }
  // The duration of the longest step, and what that step did.
  std::uint64_t LongestStepUs() const noexcept { return longestStepUs_; }
  const char* LongestStepName() const noexcept;

 private:
  enum class Step : std::uint8_t {
    kNone,
    kMakeFolder,
    kOpenDirectory,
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

  // Returns the part of the book's cost to which `step` counts, or null.
  Cost* CostOf(Step step) noexcept;
  // Writes the path of the current book's bundle to bundlePath_. Returns false
  // if the path would be too long.
  bool NameBundle() noexcept;
  // Ends the current book because the importer failed.
  void FailImporting() noexcept;
  // Records the figures of the chapter that the importer has just imported.
  void TakeChapter() noexcept;
  // Records how much memory the table of rules and the names of the sheets use,
  // if it is the most so far.
  void TakeMostOfTheRules() noexcept;
  // Writes line `index` of the current book's figures to `line`. Returns false
  // if there is no such line.
  bool BookLine(std::size_t index, core::LogLine& line) const noexcept;
  // Moves to the step that the walk does next.
  void LookForBook() noexcept;
  // Ends the current book with a failure: logs the reason, removes what
  // the check wrote of the book's bundle, and moves to the next book.
  void FailBook(std::string_view why, std::string_view status) noexcept;
  // Ends the run with a failure.
  void Fail(std::string_view why, std::string_view status) noexcept;
  void EndBook() noexcept;
  void CloseBook() noexcept;
  void MoveTo(Step step) noexcept;
  void Finish() noexcept;
  std::string_view Path() const noexcept { return walk_.Path(); }
  std::string_view BundlePath() const noexcept { return {bundlePath_.data(), bundlePathLength_}; }

  reader::StorageMeter meter_;
  core::Clock& clock_;
  core::TraceStream& stream_;
  std::array<char, kMostFolder> folder_{};
  std::size_t folderLength_ = 0;

  State state_ = State::kIdle;
  Step step_ = Step::kNone;
  std::size_t count_ = 0;  // The pieces of the current step that are done.
  bool yield_ = false;     // Whether the turn ends after the current step.
  std::uint64_t longestStepUs_ = 0;
  Step longestStep_ = Step::kNone;
  std::uint32_t beganTrace_ = 0;
  std::uint32_t bookBeganTrace_ = 0;

  // Finds the books. It reads storage through the meter.
  BookWalk walk_{meter_, stream_, "import check"};
  std::array<char, core::Storage::kMaxPath> bundlePath_{};
  std::size_t bundlePathLength_ = 0;

  std::uint32_t books_ = 0;
  std::uint32_t failedBooks_ = 0;
  Figures totals_;
  Figures book_;
  // Whether the check has created the file of the current book's bundle.
  bool bundleMade_ = false;
  // How many of the current book's pictures the EPUB contains, and how many
  // passes through the ZIP directory the bundler made to find them.
  std::uint32_t picturesPresent_ = 0;
  std::uint32_t passes_ = 0;
  // The current chapter: its number, its cost, its drop caps, and its pictures.
  std::uint32_t chapter_ = 0;
  Cost chapterCost_;
  std::uint32_t chapterDropped_ = 0;
  std::uint32_t chapterPictures_ = 0;
  std::uint32_t chapterPicturesUnknown_ = 0;
  std::uint32_t chapterPicturesAlone_ = 0;
  std::uint32_t chapterPicturesSized_ = 0;
  // The checksum of the records that the check committed, to compare with the
  // records that it reads back.
  std::uint32_t committedChecksum_ = 0;
  // The position in reading the bundle back: the table, and the offset in the
  // file.
  std::size_t table_ = 0;
  std::uint32_t readBackAt_ = 0;
  // The position in reading the chapters' characters, and the result.
  enum class Characters : std::uint8_t { kRecord, kOpen, kRead };
  std::size_t charactersChapter_ = 0;
  Characters charactersStage_ = Characters::kRecord;
  layout::CharactersFound found_;

  // The importer uses storage through the meter. The check also reads each
  // bundle back through it.
  reader::BookImporter importer_;
  // For the characters of a book. `characters_` uses the importer's memory for
  // the characters of a chapter, and `segment_` uses the importer's spare page.
  // Both are free while a bundle is open for reading.
  core::ByteMap* fontMap_ = nullptr;
  draw::FontImage fonts_;
  bool hasFonts_ = false;
  epub::CharacterSet characters_;
  epub::SegmentReader segment_;
  layout::FontCoverage coverage_;
};

}  // namespace bn::checks
