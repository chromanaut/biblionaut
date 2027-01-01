#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>

#include "app/device_check.h"
#include "books/card_paths.h"
#include "books/storage_meter.h"
#include "core/block_file.h"
#include "core/clock.h"
#include "core/storage.h"
#include "core/trace_stream.h"
#include "epub/bundle.h"
#include "epub/segment.h"
#include "hyphenation/built_in.h"
#include "layout/chapter_pager.h"
#include "layout/hyphenator.h"
#include "layout/line_breaker.h"
#include "layout/made_up_face.h"
#include "layout/made_up_setting.h"
#include "layout/page_chooser.h"
#include "layout/page_digest.h"
#include "layout/paragraph_setter.h"

namespace bn::core {
class LogLine;
}  // namespace bn::core

namespace bn::checks {

// Times the pages of books on a device, for each way in which the reader can
// reach a page, and shows whether the device lays out the same pages as
// `bn-pages figures` on the desktop. docs/pages-check.md describes the check,
// its output, and where its bundles come from. The check writes nothing to the
// card.
//
// The check opens each bundle in kFolder, and lays out each imported chapter
// once for each Way. It logs its figures as lines of text on the diagnostic
// stream.
//
// Each Tick() runs steps for about kSliceUs, and can overrun by the length of
// its last step. A Tick() ends after it logs a line about a bundle, so that the
// serial port has time to send the line.
//
// Used by one task. The object is too big for a stack, so allocate it on the
// heap. Most of it is the records of a page's lines and the setter's memory.
class PagesCheck final : public reader::DeviceCheck {
 public:
  enum class State : std::uint8_t {
    kIdle,  // Never run.
    kRunning,
    kPassed,  // The check laid out every imported chapter in every way, and both passes down produced the same pages.
    kFailed,
  };

  // The passes over each chapter, in order. kDown goes from the first line to
  // the end, and kUp from the end to the first line. kEntered lays out each
  // page as when the reader opens the book at that place. kDownTimed is kDown
  // again, and times every step of the pager.
  enum class Way : std::uint8_t { kDown, kUp, kEntered, kDownTimed };
  static constexpr std::size_t kWays = 4;

  // The book viewer's folder of bundles (books/card_paths.h).
  static constexpr std::string_view kFolder = reader::kBundleFolder;
  // How the check lays out a page. These are the defaults of `bn-pages`.
  static constexpr std::uint16_t kWidth = 1760;
  static constexpr std::uint16_t kHeight = 760;
  static constexpr std::size_t kNodes = layout::LineBreaker::kUsualNodes;
  static constexpr std::size_t kRecords = layout::ParagraphSetter::kUsualRecords;
  // A line is at least one pixel high, so a page cannot have more lines than
  // this.
  static constexpr std::size_t kLines = std::size_t{kHeight} + 1;
  // The most steps of the pager in one step of the check.
  static constexpr std::size_t kPagerSteps = 64;
  // How long one Tick() works before it returns.
  static constexpr std::uint64_t kSliceUs = 20'000;
  // The times by which the check groups pages, in microseconds.
  static constexpr std::array<std::uint32_t, 7> kWithinUs = {10'000,  25'000,  50'000,   100'000,
                                                             250'000, 500'000, 1'000'000};

  // The figures of one way through a chapter, or through several chapters.
  struct WayFigures {
    std::uint64_t pages = 0;
    std::uint64_t lines = 0;
    std::uint32_t checksum = 0;   // The checksum of the pages (layout/page_digest.h).
    std::uint64_t cutShort = 0;   // The pages that ended early because the pager had no room for more lines.
    std::uint32_t mostLines = 0;  // The most lines on one page.
    // The steps of the pager, the calls of the segment reader and of the setter
    // in those steps, and the lines that the calls produced.
    std::uint64_t steps = 0;
    std::uint64_t readerCalls = 0;
    std::uint64_t setterCalls = 0;
    std::uint64_t linesSet = 0;
    // The blocks passed to the setter.
    std::uint64_t blocksSet = 0;
    // The blocks of which the pager read only the head, for the values that a
    // block passes to the next block.
    std::uint64_t headsRead = 0;
    // The blocks reached through the index in the chapter's segment, and
    // through a location that the pager remembered.
    std::uint64_t blocksFound = 0;
    std::uint64_t blocksKnown = 0;
    // The blocks read on the way to another block.
    std::uint64_t blocksPassed = 0;
    // The characters passed to the setter, the characters on the pages, and the
    // bytes that the face measured.
    std::uint64_t charactersSet = 0;
    std::uint64_t charactersShown = 0;
    std::uint64_t bytesMeasured = 0;
    // The reads of storage.
    std::uint64_t reads = 0;
    std::uint64_t readBytes = 0;
    // The time of all the pages, and the part of it that storage took.
    std::uint64_t us = 0;
    std::uint64_t cardUs = 0;
    // The number of pages for each time in kWithinUs. Each page counts only for
    // the shortest time that it fits in. The last element counts the pages that
    // took longer than every time.
    std::array<std::uint32_t, kWithinUs.size() + 1> within{};
    // The slowest page: its chapter, the place where the check requested it,
    // and what it cost.
    std::uint64_t longestUs = 0;
    std::uint32_t longestChapter = 0;
    layout::ChapterPlace longestAt;
    std::uint32_t longestBlocksSet = 0;
    std::uint64_t longestCharactersSet = 0;
    std::uint32_t longestReads = 0;
    // Set only for kDownTimed: the time of the longest step, whether that step
    // called the segment reader and not the setter, and how many lines it
    // produced.
    std::uint64_t longestStepUs = 0;
    bool longestStepRead = false;
    std::uint32_t longestStepLines = 0;
  };

  // The figures of one bundle, or of all the bundles together.
  struct BundleFigures {
    std::uint32_t documents = 0;  // The documents in the spine.
    std::uint32_t chapters = 0;   // The imported chapters. The check lays out only these.
    std::uint64_t blocks = 0;
    std::uint64_t characters = 0;
    // The cost of opening the bundle, and of opening its chapters. Opening a
    // chapter reads its record and the directory of its segment.
    std::uint64_t openUs = 0;
    std::uint32_t openReads = 0;
    std::uint64_t chaptersUs = 0;
    std::uint32_t chaptersReads = 0;
    std::uint64_t longestChapterUs = 0;
    std::array<WayFigures, kWays> ways{};
  };

  // `tables` are the hyphenation tables. The check hyphenates a run of text
  // only if there is a table for the run's language. `defaultLanguage` is the
  // language tag for a book that names no language. Everything passed in must
  // outlast the check.
  PagesCheck(core::Storage& storage, core::Clock& clock, core::TraceStream& stream,
             std::span<const hyphenation::Patterns> tables = {}, std::string_view defaultLanguage = {}) noexcept;

  PagesCheck(const PagesCheck&) = delete;
  PagesCheck& operator=(const PagesCheck&) = delete;
  ~PagesCheck() override = default;

  // Starts a run, unless one is active.
  void Begin() noexcept override;

  // Does the next steps of the run, if one is active.
  void Tick() noexcept override;

  bool Working() const noexcept override { return state_ == State::kRunning; }
  // Returns false after a turn that logged a line about a bundle, so that the
  // loop pauses while the serial port sends the line.
  bool WorkWaiting() const noexcept override { return Working() && !yield_; }

  State CurrentState() const noexcept { return state_; }

  // The number of bundles that the current or last run found, and how many of
  // them failed. A run can also fail without a failed bundle, for example if
  // the check cannot list the folder.
  std::uint32_t Bundles() const noexcept { return bundles_; }
  std::uint32_t BundlesFailed() const noexcept { return bundlesFailed_; }
  // The figures of the current or last bundle, and of all the bundles that the
  // check completed. The totals have no checksums.
  const BundleFigures& LastBundle() const noexcept { return bundle_; }
  const BundleFigures& Totals() const noexcept { return totals_; }
  // Returns whether the check opened a hyphenation table.
  bool Hyphenating() const noexcept { return tableOpen_; }
  // The duration of the longest step, and what that step did.
  std::uint64_t LongestStepUs() const noexcept { return longestStepUs_; }
  const char* LongestStepName() const noexcept;

  // Returns the name of a way in the log: "down", "up", "entered", or "down
  // again".
  static const char* WayName(Way way) noexcept;

 private:
  enum class Step : std::uint8_t {
    kNone,
    kOpenTable,
    kOpenFolder,
    kNextBundle,
    kOpenBundle,
    kNextChapter,
    kOpenChapter,
    kPage,
    kTakePage,
    kSayBundle,
  };

  enum class Opened : std::uint8_t { kNothing, kBundle, kChapter };

  // The counts when the check began a page. The check subtracts them from the
  // counts at the page's end.
  struct Mark {
    reader::StorageMeter::Counts card;
    std::uint32_t blocksSet = 0;
    std::uint32_t headsRead = 0;
    std::uint32_t blocksFound = 0;
    std::uint32_t blocksKnown = 0;
    std::uint32_t blocksPassed = 0;
    std::uint64_t charactersSet = 0;
    std::uint64_t bytesMeasured = 0;
  };

  void DoStep() noexcept;
  void OpenTable() noexcept;
  void OpenFolder() noexcept;
  void NextBundle() noexcept;
  void OpenBundle() noexcept;
  void NextChapter() noexcept;
  void OpenChapter() noexcept;
  void Page() noexcept;
  void TakePage() noexcept;
  void SayBundle() noexcept;

  // Adds the time and the reads of opening a bundle or a chapter to the
  // figures, if the check has just opened one.
  void SettleOpening() noexcept;
  // Begins the way `way` through the current chapter, or ends the chapter if
  // `way` is past the last way.
  void BeginWay(std::size_t way) noexcept;
  // Begins the page at place_ in the current way.
  void BeginPage() noexcept;
  Mark Now() const noexcept;
  // Writes line `index` of the current bundle's figures to `line`. Returns
  // false if there is no such line.
  bool BundleLine(std::size_t index, core::LogLine& line) const noexcept;
  // Logs why the check cannot complete the current bundle, and moves to the
  // next bundle.
  void FailBundle(std::string_view why, std::string_view status) noexcept;
  // Logs why the run cannot continue, and ends it.
  void Fail(std::string_view why, std::string_view status) noexcept;
  void EndBundle() noexcept;
  void MoveTo(Step step) noexcept;
  void Finish() noexcept;
  WayFigures& Current() noexcept { return bundle_.ways[way_]; }

  reader::StorageMeter meter_;
  core::Clock& clock_;
  core::TraceStream& stream_;
  std::span<const hyphenation::Patterns> tables_;
  std::string_view defaultLanguage_;

  State state_ = State::kIdle;
  Step step_ = Step::kNone;
  std::size_t count_ = 0;  // The pieces of the current step that are done.
  bool yield_ = false;     // Whether the turn ends after the current step.
  std::uint64_t longestStepUs_ = 0;
  Step longestStep_ = Step::kNone;
  std::uint32_t beganTrace_ = 0;
  std::uint32_t bundleBeganTrace_ = 0;

  // The folder's listing, and the path of the current bundle. The first
  // prefixLength_ characters are the folder's path and a slash.
  core::DirectoryHandle listing_ = core::kNoDirectory;
  std::array<char, core::Storage::kMaxPath + 1> path_{};
  std::size_t prefixLength_ = 0;
  std::size_t pathLength_ = 0;
  std::uint32_t bundles_ = 0;
  std::uint32_t bundlesFailed_ = 0;
  bool stopped_ = false;  // Set by Fail().

  // The current bundle, and its current chapter.
  BundleFigures bundle_;
  BundleFigures totals_;
  std::array<layout::PageDigest, kWays> digests_{};
  std::uint32_t chapter_ = 0;  // The current document in the spine.
  epub::BundleChapter record_;
  // The language that the book names.
  std::array<std::uint8_t, epub::kSegmentMostLanguage> bookLanguageRoom_{};
  std::string_view bookLanguage_;
  bool bundleAgrees_ = true;  // Whether both passes down produced the same pages.
  // Whether the check is opening a bundle or a chapter, the card's counts when
  // the opening began, and the time that it has taken so far.
  Opened opened_ = Opened::kNothing;
  reader::StorageMeter::Counts opening_;
  std::uint64_t openingUs_ = 0;

  // The current page.
  std::size_t way_ = 0;
  bool pageBegun_ = false;
  layout::ChapterPlace place_;
  Mark pageBegan_;
  std::uint64_t pageUs_ = 0;

  // For laying out the pages.
  bool tableOpen_ = false;
  // One hyphenator for each table.
  std::unique_ptr<layout::Hyphenator[]> hyphenators_;
  std::size_t hyphenatorCount_ = 0;
  layout::MadeUpFace face_;
  layout::MadeUpSetting setting_;
  std::array<layout::LineBreaker::Node, kNodes> nodes_{};
  std::array<layout::ParagraphSetter::Record, kRecords> records_{};
  layout::ParagraphSetter setter_;
  std::array<layout::PageFromBottom::Entry, kLines> entries_{};
  std::array<layout::ChapterLine, kLines> lines_{};

  // Aligned to four bytes, and a multiple of four bytes long, so that a
  // device's card driver can read into them directly.
  alignas(4) std::array<std::uint8_t, epub::kBundlePageBytes> fileBuffer_{};
  alignas(4) std::array<std::uint8_t, epub::kBundlePageBytes> bundlePage_{};
  alignas(4) std::array<std::uint8_t, epub::kBundlePageBytes> readerPage_{};
  core::BlockFile file_;
  epub::Bundle book_;
  epub::SegmentReader reader_;
  layout::ChapterPager pager_;
};

}  // namespace bn::checks
