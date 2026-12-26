#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>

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
#include "reader/card_paths.h"
#include "reader/device_check.h"
#include "reader/storage_meter.h"

namespace bn::reader {
class LogLine;
}  // namespace bn::reader

namespace bn::checks {

// Times the pages of books on a device. The chapter pager
// (layout/chapter_pager.h) lays out every chapter of every bundle in the
// card's kFolder in pages, in each of the ways a reader can reach a page.
// The check writes nothing to the card.
//
// For each bundle (epub/bundle.h), in the order the card lists them, it
// opens the bundle and then each chapter that has been imported, and goes
// through the chapter four times:
//
//   down      from the chapter's first line, each page starting where the
//             one before it ended: what turning to the next page does;
//   up        from the chapter's end, each page the one above the page
//             before: what turning back does;
//   entered   the pages that `down` reached, laid out again, each as the
//             pager shows a chapter entered at the page's first line, after
//             the check has the pager forget what it knew about the blocks:
//             what opening a book at a saved place does, except for opening
//             the bundle and the chapter, which the check times separately;
//   down again, as down, but the check reads the clock around every step
//             of the pager, which costs some time and finds the longest
//             step.
//
// The check lays out the pages as `bn-pages` does: by the made-up rules
// (layout/made_up_setting.h) in the made-up face, on a page kWidth wide and
// kHeight high, with kNodes nodes and kRecords records for the setter, and
// with a record and an entry for every line a page could hold, so that no
// page is cut short for lack of them. It hyphenates a run's words with the
// table for the run's language among those the check was given (the
// application passes it the built-in ones), and does not hyphenate them at
// all where it has no table for that language
// (layout/chapter_hyphenators.h). It reads the book's own language when it
// opens the bundle, and uses the application's default language where the book
// names none. So for the same bundle and table, `bn-pages figures` prints
// the pages, the lines and the checksum (layout/page_digest.h) that this
// check logs for each of the first three ways, and a device can be shown
// to reach the same pages as the desktop.
//
// Beside those, the check logs for each way: how long the pages took, and
// the card's share of that; what the pager did for them (blocks set, heads
// read, blocks found by the index or by a place kept, blocks read through,
// steps and calls); how many characters the pager passed to the setter for
// the characters the pages hold, which is what keeping the place where
// each of a block's lines begins would save; the page that took longest;
// and how many pages took how long.
//
// The check works for about kSliceUs each Tick() and then returns to the
// application, as the other checks do. A step is one piece of opening a
// bundle or a chapter; or steps of the pager, up to the first one that
// calls the segment reader and at most kPagerSteps; or one line of what
// the check found, after which the turn ends, so that the check does not
// send the serial line more than it can hold.
//
// Used by one task. It is about 65 KB, most of it the records of a page's lines
// and the memory the setter works in: too big for a stack.
class PagesCheck final : public reader::DeviceCheck {
 public:
  enum class State : std::uint8_t {
    kIdle,  // Never run.
    kRunning,
    kPassed,  // Every chapter was laid out every way, with the same pages both times down.
    kFailed,
  };

  // The ways the check walks a chapter, in order.
  enum class Way : std::uint8_t { kDown, kUp, kEntered, kDownTimed };
  static constexpr std::size_t kWays = 4;

  // Where the bundles are on the card: the book viewer's bundles
  // (reader/card_paths.h).
  static constexpr std::string_view kFolder = reader::kBundleFolder;
  // How the check lays out a page: as `bn-pages` does by default.
  static constexpr std::uint16_t kWidth = 1760;
  static constexpr std::uint16_t kHeight = 760;
  static constexpr std::size_t kNodes = layout::LineBreaker::kUsualNodes;
  static constexpr std::size_t kRecords = layout::ParagraphSetter::kUsualRecords;
  // A line is at least a pixel high, so a page holds no more lines than
  // this.
  static constexpr std::size_t kLines = std::size_t{kHeight} + 1;
  // The most steps of the pager in one step of the check.
  static constexpr std::size_t kPagerSteps = 64;
  // How long one Tick() works before it returns.
  static constexpr std::uint64_t kSliceUs = 20'000;
  // The check counts pages by how long they took: within each of these, in
  // microseconds, and longer than the last.
  static constexpr std::array<std::uint32_t, 7> kWithinUs = {10'000,  25'000,  50'000,   100'000,
                                                             250'000, 500'000, 1'000'000};

  // The figures for walking chapters one way.
  struct WayFigures {
    std::uint64_t pages = 0;
    std::uint64_t lines = 0;
    std::uint32_t checksum = 0;   // Of the pages (layout/page_digest.h).
    std::uint64_t cutShort = 0;   // Pages that hold fewer lines than they might.
    std::uint32_t mostLines = 0;  // The most lines on one page.
    // What the pager did: its steps, the calls of the segment reader and
    // of the setter in them, and the lines those calls produced;
    std::uint64_t steps = 0;
    std::uint64_t readerCalls = 0;
    std::uint64_t setterCalls = 0;
    std::uint64_t linesSet = 0;
    // blocks passed to the setter, heads read for what a block passes on
    // to the next, blocks reached by the index and by a place the pager had
    // kept, and blocks read through on the way to another;
    std::uint64_t blocksSet = 0;
    std::uint64_t headsRead = 0;
    std::uint64_t blocksFound = 0;
    std::uint64_t blocksKnown = 0;
    std::uint64_t blocksPassed = 0;
    // the characters the pager passed to the setter, those the pages'
    // lines hold, and the bytes the face measured;
    std::uint64_t charactersSet = 0;
    std::uint64_t charactersShown = 0;
    std::uint64_t bytesMeasured = 0;
    // and the reads of storage.
    std::uint64_t reads = 0;
    std::uint64_t readBytes = 0;
    // How long it all took, and how much of that was inside storage.
    std::uint64_t us = 0;
    std::uint64_t cardUs = 0;
    // How many pages took no longer than each of kWithinUs and longer than
    // the one before it; and, last, longer than any.
    std::array<std::uint32_t, kWithinUs.size() + 1> within{};
    // The page that took longest: its chapter, the place it was requested
    // at, and what it cost.
    std::uint64_t longestUs = 0;
    std::uint32_t longestChapter = 0;
    layout::ChapterPlace longestAt;
    std::uint32_t longestBlocksSet = 0;
    std::uint64_t longestCharactersSet = 0;
    std::uint32_t longestReads = 0;
    // With every step timed: the longest step, whether it called the
    // segment reader (or else the setter), and how many lines it produced.
    std::uint64_t longestStepUs = 0;
    bool longestStepRead = false;
    std::uint32_t longestStepLines = 0;
  };

  // The figures for a bundle, or for all of them together.
  struct BundleFigures {
    std::uint32_t documents = 0;  // Of the spine.
    std::uint32_t chapters = 0;   // Those that have been imported, which are the ones the check lays out.
    std::uint64_t blocks = 0;
    std::uint64_t characters = 0;
    // Opening the bundle, and opening its chapters, which reads each
    // chapter's record and its segment's directory.
    std::uint64_t openUs = 0;
    std::uint32_t openReads = 0;
    std::uint64_t chaptersUs = 0;
    std::uint32_t chaptersReads = 0;
    std::uint64_t longestChapterUs = 0;
    std::array<WayFigures, kWays> ways{};
  };

  // `tables` are the hyphenation tables that the check hyphenates words
  // with, or none for no hyphenation. `defaultLanguage` is the tag of the
  // application's default language, which the check assumes for a book that
  // names none. Both must stay in place for as long as the check exists.
  PagesCheck(core::Storage& storage, core::Clock& clock, core::TraceStream& stream,
             std::span<const hyphenation::Patterns> tables = {}, std::string_view defaultLanguage = {}) noexcept;

  PagesCheck(const PagesCheck&) = delete;
  PagesCheck& operator=(const PagesCheck&) = delete;
  ~PagesCheck() override = default;

  // Starts a run from the beginning, unless one is under way.
  void Begin() noexcept override;

  // Does the next pieces of a run, if one is under way.
  void Tick() noexcept override;

  bool Working() const noexcept override { return state_ == State::kRunning; }
  // False after a turn that ended early for the serial line, so that the
  // loop's pause gives the line time to send what the check logged.
  bool WorkWaiting() const noexcept override { return Working() && !yield_; }

  State CurrentState() const noexcept { return state_; }

  // For the last run, or for the run under way so far: how many bundles
  // the check found, and how many of them it could not walk (a run can also
  // fail without one, where the folder cannot be listed or holds none);
  std::uint32_t Bundles() const noexcept { return bundles_; }
  std::uint32_t BundlesFailed() const noexcept { return bundlesFailed_; }
  // the figures for the bundle it walked last, or the current one; and for
  // all the bundles it walked to their end, together (but
  // not their checksums).
  const BundleFigures& LastBundle() const noexcept { return bundle_; }
  const BundleFigures& Totals() const noexcept { return totals_; }
  // Whether the check hyphenates words.
  bool Hyphenating() const noexcept { return tableOpen_; }
  // How long the longest step took, and what it was doing.
  std::uint64_t LongestStepUs() const noexcept { return longestStepUs_; }
  const char* LongestStepName() const noexcept;

  // The name the check logs for a way: "down", "up", "entered", "down again".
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

  // The counts when the check began a page, to subtract from the counts
  // when the page ends.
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

  // When what the check was opening is open: counts its time and its
  // reads.
  void SettleOpening() noexcept;
  // Begins the way `way` through the current chapter, or ends the chapter
  // if `way` is past the last way.
  void BeginWay(std::size_t way) noexcept;
  // Begins the page at place_, in the current way.
  void BeginPage() noexcept;
  Mark Now() const noexcept;
  // Puts line `index` of the current bundle's figures into `line`. Returns
  // false if there is no such line.
  bool BundleLine(std::size_t index, reader::LogLine& line) const noexcept;
  // When the check cannot walk the current bundle: logs that, and
  // moves on to the next.
  void FailBundle(std::string_view why, std::string_view status) noexcept;
  // When the run cannot continue at all.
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
  std::size_t count_ = 0;  // Pieces done within the step.
  bool yield_ = false;     // The turn ends after the current step.
  std::uint64_t longestStepUs_ = 0;
  Step longestStep_ = Step::kNone;
  std::uint32_t beganTrace_ = 0;
  std::uint32_t bundleBeganTrace_ = 0;

  // The folder, and the path of the current bundle, which begins with the
  // folder's path.
  core::DirectoryHandle listing_ = core::kNoDirectory;
  std::array<char, core::Storage::kMaxPath + 1> path_{};
  std::size_t prefixLength_ = 0;
  std::size_t pathLength_ = 0;
  std::uint32_t bundles_ = 0;
  std::uint32_t bundlesFailed_ = 0;
  bool stopped_ = false;  // The run could not continue (Fail()).

  // The current bundle, and its current chapter.
  BundleFigures bundle_;
  BundleFigures totals_;
  std::array<layout::PageDigest, kWays> digests_{};
  std::uint32_t chapter_ = 0;  // The current document of the spine.
  epub::BundleChapter record_;
  // The book's own language, as its bundle records it.
  std::array<std::uint8_t, epub::kSegmentMostLanguage> bookLanguageRoom_{};
  std::string_view bookLanguage_;
  bool bundleAgrees_ = true;  // Its two ways down produced the same pages.
  // What the check is opening, the card's counts when the opening began,
  // and how long it has taken.
  Opened opened_ = Opened::kNothing;
  reader::StorageMeter::Counts opening_;
  std::uint64_t openingUs_ = 0;

  // The current page.
  std::size_t way_ = 0;
  bool pageBegun_ = false;
  layout::ChapterPlace place_;
  Mark pageBegan_;
  std::uint64_t pageUs_ = 0;

  // What lays out the pages.
  bool tableOpen_ = false;
  // A hyphenator for each table.
  std::unique_ptr<layout::Hyphenator[]> hyphenators_;
  std::size_t hyphenatorCount_ = 0;
  layout::MadeUpFace face_;
  layout::MadeUpSetting setting_;
  std::array<layout::LineBreaker::Node, kNodes> nodes_{};
  std::array<layout::ParagraphSetter::Record, kRecords> records_{};
  layout::ParagraphSetter setter_;
  std::array<layout::PageFromBottom::Entry, kLines> entries_{};
  std::array<layout::ChapterLine, kLines> lines_{};

  // Aligned, and a multiple of four bytes long, so that a device's card
  // driver uses them as they are.
  alignas(4) std::array<std::uint8_t, epub::kBundlePageBytes> fileBuffer_{};
  alignas(4) std::array<std::uint8_t, epub::kBundlePageBytes> bundlePage_{};
  alignas(4) std::array<std::uint8_t, epub::kBundlePageBytes> readerPage_{};
  core::BlockFile file_;
  epub::Bundle book_;
  epub::SegmentReader reader_;
  layout::ChapterPager pager_;
};

}  // namespace bn::checks
