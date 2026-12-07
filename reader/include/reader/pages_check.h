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
#include "layout/chapter_hyphenators.h"
#include "layout/chapter_pager.h"
#include "layout/hyphenator.h"
#include "layout/line_breaker.h"
#include "layout/made_up_face.h"
#include "layout/made_up_setting.h"
#include "layout/page_chooser.h"
#include "layout/page_digest.h"
#include "layout/paragraph_setter.h"
#include "reader/device_check.h"
#include "reader/storage_meter.h"

namespace bn::reader {

class LogLine;

// Times the pages of books on a device: every chapter of every bundle in
// the card's kFolder, set in pages by the chapter pager
// (layout/chapter_pager.h) in each of the ways a reader comes to a page.
// It writes nothing to the card.
//
// For each bundle (epub/bundle.h), in the order the card lists them, it
// opens the bundle and then each chapter that was imported, and goes
// through the chapter four times:
//
//   down      from the chapter's first line, each page from where the one
//             before ended: what turning to the next page is;
//   up        from the chapter's end, each page the one above the page
//             before: what turning back is;
//   entered   the pages `down` came to again, each as a chapter entered at
//             its first line is shown, with the pager made to forget what
//             it knew of the blocks before: what opening a book at a saved
//             place is, but for the opening of the bundle and the chapter,
//             which are timed by themselves;
//   down again, with the clock read round every step of the pager, which
//             costs it something and finds the longest step.
//
// The pages are set as `bn-pages` sets them: by the made-up rules
// (layout/made_up_setting.h) in the made-up face, on a page kWidth wide and
// kHeight high, with kNodes nodes and kRecords records for the setter and
// a record and an entry for every line a page could hold, so that no page
// is cut short for want of them. A run's words are broken by the table of
// its language among those the check was given (the application gives it
// the built-in ones), and not at all where none is of it
// (layout/chapter_hyphenators.h): the book's own language is read when its
// bundle is opened, the reader's default language standing for it where it
// names none. So `bn-pages figures` prints, for
// the same bundle and table, the pages, the lines and the checksum
// (layout/page_digest.h) this prints for each of the first three ways, and
// a device can be shown to come to the pages the desktop does.
//
// What it says of each way, beside those: how long the pages took, and the
// card's share of that; what the pager did for them (blocks set, heads
// read, blocks found by the index, by a place kept and read through,
// steps and calls); how
// many characters it had set for the characters the pages hold, which is
// what keeping where a block's lines begin would save; the page that took
// longest and how many pages took how long.
//
// It works for about kSliceUs each Tick() and then lets the application
// carry on, as the other checks do. A step is one piece of opening a
// bundle or a chapter; or steps of the pager, as far as the first that
// calls the reader and kPagerSteps at the most; or one line of what it
// found, after which the turn ends, so that the serial line is not given
// more than it holds.
//
// Used by one task. It is 64 KB, most of it the records of a page's lines
// and what the setter works in: too big for a stack.
class PagesCheck final : public DeviceCheck {
 public:
  enum class State : std::uint8_t {
    kIdle,  // Never run.
    kRunning,
    kPassed,  // Every chapter was set every way, and came to the same pages both times down.
    kFailed,
  };

  // The ways a chapter is gone through, in order.
  enum class Way : std::uint8_t { kDown, kUp, kEntered, kDownTimed };
  static constexpr std::size_t kWays = 4;

  // Where the bundles are on the card.
  static constexpr std::string_view kFolder = "/pages";
  // What a page is set to: as `bn-pages` sets one by default.
  static constexpr std::uint16_t kWidth = 1760;
  static constexpr std::uint16_t kHeight = 760;
  static constexpr std::size_t kNodes = layout::LineBreaker::kUsualNodes;
  static constexpr std::size_t kRecords = layout::ParagraphSetter::kUsualRecords;
  // A line is a pixel high at the least, so a page holds no more lines
  // than this.
  static constexpr std::size_t kLines = std::size_t{kHeight} + 1;
  // The most steps of the pager at one step of the check.
  static constexpr std::size_t kPagerSteps = 64;
  // How long one Tick() works for before it lets go.
  static constexpr std::uint64_t kSliceUs = 20'000;
  // Pages are counted by how long they took: within each of these, in
  // microseconds, and longer than the last.
  static constexpr std::array<std::uint32_t, 7> kWithinUs = {10'000,  25'000,  50'000,   100'000,
                                                             250'000, 500'000, 1'000'000};

  // What going through chapters one way came to.
  struct WayFigures {
    std::uint64_t pages = 0;
    std::uint64_t lines = 0;
    std::uint32_t checksum = 0;   // Of the pages (layout/page_digest.h).
    std::uint64_t cutShort = 0;   // Pages that hold fewer lines than they might.
    std::uint32_t mostLines = 0;  // The most lines on one page.
    // What the pager did: its steps, the calls of the reader and of the
    // setter in them, and the lines those gave out;
    std::uint64_t steps = 0;
    std::uint64_t readerCalls = 0;
    std::uint64_t setterCalls = 0;
    std::uint64_t linesSet = 0;
    // blocks given to the setter, heads read for what a block gives the
    // next, blocks gone to by the index and by a place the pager had kept,
    // and blocks read through on the way to another;
    std::uint64_t blocksSet = 0;
    std::uint64_t headsRead = 0;
    std::uint64_t blocksFound = 0;
    std::uint64_t blocksKnown = 0;
    std::uint64_t blocksPassed = 0;
    // the characters the setter was given, those the pages' lines hold,
    // and the bytes the face measured;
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
    // The page that took longest: its chapter, the place it was asked for
    // at, and what it took.
    std::uint64_t longestUs = 0;
    std::uint32_t longestChapter = 0;
    layout::ChapterPlace longestAt;
    std::uint32_t longestBlocksSet = 0;
    std::uint64_t longestCharactersSet = 0;
    std::uint32_t longestReads = 0;
    // With every step timed: the longest step, whether it called the
    // reader (or else the setter), and how many lines it gave out.
    std::uint64_t longestStepUs = 0;
    bool longestStepRead = false;
    std::uint32_t longestStepLines = 0;
  };

  // What a bundle came to; or all of them together.
  struct BundleFigures {
    std::uint32_t documents = 0;  // Of the spine.
    std::uint32_t chapters = 0;   // Those that were imported, which are the ones set.
    std::uint64_t blocks = 0;
    std::uint64_t characters = 0;
    // Opening the bundle; and opening its chapters, each its record and
    // its segment's directory.
    std::uint64_t openUs = 0;
    std::uint32_t openReads = 0;
    std::uint64_t chaptersUs = 0;
    std::uint32_t chaptersReads = 0;
    std::uint64_t longestChapterUs = 0;
    std::array<WayFigures, kWays> ways{};
  };

  // `tables` are the hyphenation tables words are broken by, none for no
  // breaking, and `defaultLanguage` the tag of the reader's default
  // language, which a book that names none is taken to be in. Both have to
  // stay where they are for as long as the check does.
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

  State CurrentState() const noexcept { return state_; }

  // Of the last run, or of the one under way so far: how many bundles were
  // found, and how many of them could not be gone through;
  std::uint32_t Bundles() const noexcept { return bundles_; }
  std::uint32_t BundlesFailed() const noexcept { return bundlesFailed_; }
  // the bundle gone through last, or in hand; and all of those that were
  // gone through to their end, together (their checksums are not).
  const BundleFigures& LastBundle() const noexcept { return bundle_; }
  const BundleFigures& Totals() const noexcept { return totals_; }
  // Whether words are being broken.
  bool Hyphenating() const noexcept { return tableOpen_; }
  // How long the longest step took, and what it was doing.
  std::uint64_t LongestStepUs() const noexcept { return longestStepUs_; }
  const char* LongestStepName() const noexcept;

  // The name a way is said by: "down", "up", "entered", "down again".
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

  // What had been done when a page was begun, to take from what has been
  // done when it ends.
  struct Mark {
    StorageMeter::Counts card;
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

  // What was being opened is open: its time and its reads are counted.
  void SettleOpening() noexcept;
  // Begins the way `way` through the chapter in hand, or ends the chapter
  // if there is none after it.
  void BeginWay(std::size_t way) noexcept;
  // Begins the page at place_, the way in hand.
  void BeginPage() noexcept;
  Mark Now() const noexcept;
  // Puts line `index` of what the bundle in hand came to into `line`.
  // False if it has no such line.
  bool BundleLine(std::size_t index, LogLine& line) const noexcept;
  // The bundle in hand cannot be gone through: says so, and goes on to
  // the next.
  void FailBundle(std::string_view why, std::string_view status) noexcept;
  // The run cannot go on at all.
  void Fail(std::string_view why, std::string_view status) noexcept;
  void EndBundle() noexcept;
  void MoveTo(Step step) noexcept;
  void Finish() noexcept;
  WayFigures& Current() noexcept { return bundle_.ways[way_]; }

  StorageMeter meter_;
  core::Clock& clock_;
  core::TraceStream& stream_;
  std::span<const hyphenation::Patterns> tables_;
  std::string_view defaultLanguage_;

  State state_ = State::kIdle;
  Step step_ = Step::kNone;
  std::size_t count_ = 0;  // Pieces done within the step.
  bool yield_ = false;     // The turn is to end after the step in hand.
  std::uint64_t longestStepUs_ = 0;
  Step longestStep_ = Step::kNone;
  std::uint32_t beganTrace_ = 0;
  std::uint32_t bundleBeganTrace_ = 0;

  // The folder, and the path of the bundle in hand, which begins with the
  // folder's.
  core::DirectoryHandle listing_ = core::kNoDirectory;
  std::array<char, core::Storage::kMaxPath + 1> path_{};
  std::size_t prefixLength_ = 0;
  std::size_t pathLength_ = 0;
  std::uint32_t bundles_ = 0;
  std::uint32_t bundlesFailed_ = 0;

  // The bundle in hand, and its chapter.
  BundleFigures bundle_;
  BundleFigures totals_;
  std::array<layout::PageDigest, kWays> digests_{};
  std::uint32_t chapter_ = 0;  // The document of the spine in hand.
  epub::BundleChapter record_;
  // The book's own language, as its bundle has it.
  std::array<std::uint8_t, epub::kSegmentMostLanguage> bookLanguageRoom_{};
  std::string_view bookLanguage_;
  bool bundleAgrees_ = true;  // Its two ways down came to the same pages.
  // What is being opened, what the card had done when that began, and how
  // long it has taken.
  Opened opened_ = Opened::kNothing;
  StorageMeter::Counts opening_;
  std::uint64_t openingUs_ = 0;

  // The page in hand.
  std::size_t way_ = 0;
  bool pageBegun_ = false;
  layout::ChapterPlace place_;
  Mark pageBegan_;
  std::uint64_t pageUs_ = 0;

  // What sets the pages.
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

  // Aligned, and a multiple of four long, so that a device's card driver
  // takes them as they are.
  alignas(4) std::array<std::uint8_t, epub::kBundlePageBytes> fileBuffer_{};
  alignas(4) std::array<std::uint8_t, epub::kBundlePageBytes> bundlePage_{};
  alignas(4) std::array<std::uint8_t, epub::kBundlePageBytes> readerPage_{};
  core::BlockFile file_;
  epub::Bundle book_;
  epub::SegmentReader reader_;
  layout::ChapterPager pager_;
};

}  // namespace bn::reader
