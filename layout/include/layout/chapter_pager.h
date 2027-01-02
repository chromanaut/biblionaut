#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "epub/segment.h"
#include "layout/block_cursor.h"
#include "layout/block_setting.h"
#include "layout/capital_gatherer.h"
#include "layout/chapter_lines.h"
#include "layout/known_blocks.h"
#include "layout/page_chooser.h"
#include "layout/paragraph_setter.h"
#include "layout/table_columns.h"

namespace bn::layout {

// The result of the pager's work.
enum class PagerStatus : std::uint8_t {
  kOk = 0,
  kMisused,      // Work began while other work was under way, or the segment reader had no chapter open.
  kNoMemory,     // Fewer line records than kMinLines, or fewer entries than PageFromBottom::kMinEntries.
  kBadHeight,    // A page of no height.
  kNoSuchBlock,  // A block that the chapter does not have.
  kReadFailed,   // The segment reader failed. ReaderStatus() returns its status.
  kSetFailed,    // The setter could not begin a block. SetterStatus() returns its status.
  kGivenUp,      // The caller stopped the work (ChapterPager::GiveUp()).
};

// The name of a status, for diagnostics: "ok", "misused", ...
const char* PagerStatusName(PagerStatus status) noexcept;

// Receives a block's lines (ChapterPager::BeginLines()).
class ChapterLineSink {
 public:
  // Receives each line, in order. Must not call the pager.
  virtual void OnChapterLine(const ChapterLine& line) noexcept = 0;

 protected:
  ~ChapterLineSink() = default;  // No code destroys a sink through this interface.
};

// Chooses a measure for a paragraph from its whole text
// (ChapterPager::UseParagraphSource()). The pager offers only a paragraph that
// is in one style, and whose text fits in epub::kSegmentMostItem bytes.
class ParagraphSource {
 public:
  // Returns the measure for the paragraph, or null to keep the usual measure.
  // The measure must stay valid until the next call, even after the pager has
  // found its page, because the next page can continue the paragraph.
  virtual TextMeasure* Prepare(std::string_view text, std::uint16_t style) noexcept = 0;

 protected:
  ~ParagraphSource() = default;
};

// Lays out a chapter in pages (docs/chapter-pager.md).
//
// The pager reads a chapter's blocks with the segment reader, lays them out in
// lines with the paragraph setter, and finds one page at a time. It returns the
// page as line records (layout/chapter_lines.h), not as text. The BlockSetting
// supplies every width, height, space, and font.
//
// Call BeginDown(), BeginUp(), BeginAbout(), or BeginLines(), and then Step()
// until it returns false. If Status() is then kOk, Page() and Lines() are the
// result, or the sink has received the block's lines. Between two pieces of
// work, the caller may use the segment reader, the setter, and the setting for
// anything else. Call Forget() after the segment reader opens another chapter,
// or after the setting's measures or hyphenators change.
//
// A step makes at most one call to the segment reader that reads, or one call
// to the setter that lays out text. A page has at most as many lines as the
// caller provided records.
//
// Used by one task.
class ChapterPager final : private TextLineSink {
 public:
  // The byte that represents a picture in the text passed to the setter.
  static constexpr char kPictureByte = 0x1A;
  // The most inline pictures of a block that each get a separate line
  // (PictureStandsAlone()). Further pictures stay in their lines of text, where
  // the setting scales them down to the line's height.
  static constexpr std::size_t kMostLonePictures = 8;
  // The fewest line records that the pager accepts.
  static constexpr std::size_t kMinLines = 8;
  // See KnownBlocks.
  static constexpr std::size_t kBlocksRemembered = KnownBlocks::kBlocksRemembered;
  static constexpr std::size_t kPlacesKept = KnownBlocks::kPlacesKept;
  // The number of table rows for which the pager remembers whether it laid them
  // out side by side.
  static constexpr std::size_t kRowsRemembered = 4;
  // The number of tables for which it remembers the number of columns that it
  // counted in the first row.
  static constexpr std::size_t kFirstRowsRemembered = 4;
  // The number of tables for which it remembers the columns page.
  static constexpr std::size_t kTablesRemembered = 4;
  // The most lines beside a drop cap, and the most bytes of a drop cap's
  // characters.
  static constexpr std::size_t kMostBeside = LineBreaker::kMaxFirstLines;
  static constexpr std::size_t kMostCapitalBytes = CapitalGatherer::kMostBytes;
  // The most characters that the pager lays out for a page but does not show.
  // For a page filled down from its first line, these are the text above the
  // page in its first block, and the text below the page in the block where it
  // ends or the next block. The limit for any other page is twice as high,
  // because the pager first lays out text to find the page's first line. It
  // then also lays out the page's own lines twice. Lines kept together that
  // move to the next page, and rows that the pager lays out again in order, add
  // to these limits.
  static constexpr std::uint64_t kMostUnshownDown = 2ULL * epub::kSegmentMostBlockCharacters;
  static constexpr std::uint64_t kMostUnshown = 2 * kMostUnshownDown;

  // The work that a step did.
  struct StepWork {
    std::uint8_t readerCalls = 0;  // Calls to the segment reader that read.
    std::uint8_t setterCalls = 0;  // Calls to the setter that lay out text.
    std::uint32_t lines = 0;       // Lines received from the setter.
  };

  // `reader` must have a chapter open when any work begins. `setter` lays out
  // the blocks, and measures their text with `measure`. `entries` is the
  // working memory of PageFromBottom, and the pager writes a page's lines to
  // `lines`.
  //
  // All arguments must outlast the pager. While work is under way, the caller
  // must not use the segment reader, the setter, the setting, or the records.
  // Two pagers can share the records if they also share the setter.
  ChapterPager(epub::SegmentReader& reader, ParagraphSetter& setter, TextMeasure& measure, BlockSetting& setting,
               std::span<PageFromBottom::Entry> entries, std::span<ChapterLine> lines) noexcept;

  ChapterPager(const ChapterPager&) = delete;
  ChapterPager& operator=(const ChapterPager&) = delete;
  // Sets the source that may choose the measure of a whole paragraph, or null
  // for none. It must outlast its use by the pager.
  void UseParagraphSource(ParagraphSource* source) noexcept {
    source_ = source;
    continues_ = false;
  }
  ~ChapterPager() = default;

  // The four functions below each begin a piece of work, for pages that are
  // `pageHeight` high. They return kMisused, and change nothing, while other
  // work is under way.

  // Finds the page that begins with the line that holds `first`. From a place
  // in a table row laid out side by side, the page begins with the row.
  //
  // If the previous page ended at `first`, the pager continues from there,
  // beginning with the lines that did not fit. If other code has used the
  // segment reader, the setter, or the setting since, the pager lays out the
  // block again from its start.
  [[nodiscard]] PagerStatus BeginDown(ChapterPlace first, std::uint16_t pageHeight) noexcept;
  // Finds the page that ends with the last line that begins before `before`. If
  // that page would begin with a line that starts a page, and so might not be
  // full, returns the page filled down from that line instead
  // (ChapterPage::filledDown). If `before` is inside a table row laid out side
  // by side, the page holds the whole row, and ChapterPage::next is after the
  // row. Pass End() for the chapter's last page.
  [[nodiscard]] PagerStatus BeginUp(ChapterPlace before, std::uint16_t pageHeight) noexcept;
  // Finds the page to show when the reader enters the chapter at `place`. The
  // page begins with the line that holds the place, or slightly above that line
  // if it is kept with the lines above it (PageHolding). Returns kNoSuchBlock
  // at the chapter's end.
  [[nodiscard]] PagerStatus BeginAbout(ChapterPlace place, std::uint16_t pageHeight) noexcept;
  // Passes the lines of one block to `sink`, which must stay valid until the
  // work ends. `top` has no meaning in these lines. The page height affects
  // whether the pager lays out a table row side by side. If the work fails, the
  // sink may already have received lines. Returns kNoSuchBlock if the chapter
  // has no such block.
  [[nodiscard]] PagerStatus BeginLines(std::uint32_t block, ChapterLineSink& sink, std::uint16_t pageHeight) noexcept;

  // Does the next step of the work. Returns false once the work has ended.
  [[nodiscard]] bool Step() noexcept;
  // The result of the last piece of work.
  PagerStatus Status() const noexcept { return status_; }
  // Stops the work under way, if there is any, with the status kGivenUp. Also
  // stops the segment reader's lookup. The caller may then begin other work.
  void GiveUp() noexcept;
  // The segment reader's status after kReadFailed, and the setter's status
  // after kSetFailed.
  epub::SegmentStatus ReaderStatus() const noexcept { return readerStatus_; }
  ParagraphStatus SetterStatus() const noexcept { return setterStatus_; }

  // The page requested, and its lines, after the work has ended with kOk. They
  // are valid until the next piece of work begins.
  const ChapterPage& Page() const noexcept { return page_; }
  std::span<const ChapterLine> Lines() const noexcept { return lines_.first(page_.lines); }

  // The place of the chapter's end.
  ChapterPlace End() const noexcept { return {.block = reader_.Blocks(), .into = 0}; }

  // Discards what the pager remembers of blocks, pictures, and tables, and the
  // lines that did not fit on the previous page.
  void Forget() noexcept;

  // The work that the last step did.
  const StepWork& LastStep() const noexcept { return step_; }
  // Counts since construction.

  // The blocks laid out, and the characters passed to the setter. Both include
  // blocks laid out more than once, and text that no page shows.
  std::uint32_t BlocksSet() const noexcept { return blocksSet_; }
  std::uint64_t CharactersSet() const noexcept { return charactersSet_; }
  // The block heads read only to learn what the block passes to the next block:
  // the space after it, and whether the two are kept together.
  std::uint32_t HeadsRead() const noexcept { return headsRead_; }
  // See BlockCursor.
  std::uint32_t BlocksFound() const noexcept { return cursor_.BlocksFound(); }
  std::uint32_t BlocksKnown() const noexcept { return cursor_.BlocksKnown(); }
  std::uint32_t BlocksPassed() const noexcept { return cursor_.BlocksPassed(); }
  // The blocks laid out with lines beside a drop cap.
  std::uint32_t CapitalsDropped() const noexcept { return capitalsDropped_; }
  // The table rows that the pager did not remember when it reached them.
  std::uint32_t RowsFound() const noexcept { return rowsFound_; }
  // The rows laid out side by side, and the rows for which the pager chose to
  // lay out the blocks in order. Both count a row each time the pager does so.
  std::uint32_t RowsSideBySide() const noexcept { return rowsSideBySide_; }
  std::uint32_t RowsInOrder() const noexcept { return rowsInOrder_; }

 private:
  enum class Job : std::uint8_t {
    kNone,
    kDown,       // Fills a page down.
    kUpFind,     // Finds the first line of a page filled up.
    kUpFill,     // Lays out the lines of a page filled up.
    kAboutFind,  // Finds the first line of the page for BeginAbout().
    kLines,      // Passes a block's lines to the sink.
  };
  // The next step in reading and laying out the current block.
  enum class Feed : std::uint8_t {
    kIdle,
    kGoing,        // Moves the segment reader to a block (BlockCursor).
    kBeforeHead,   // Reads the head of the previous block.
    kHead,         // Reads the head of the current block.
    kFirstItem,    // Reads the first item. If it is text, the setting may choose a face for the whole block.
    kFace,         // Gathers the block's text, and offers it to the setting.
    kItems,        // Reads the next item.
    kCapital,      // Passes the characters of a drop cap that is laid out as text to the setter.
    kParagraph,    // Gathers the block's text, and offers it to the paragraph source.
    kText,         // Passes the block's text to the setter.
    kPictureSize,  // Reads the size of a picture.
    kPictureByte,  // Passes the byte of a picture to the setter.
    kLoneBefore,   // Ends the line above a picture that gets a separate line.
    kLoneAfter,    // Ends that picture's line, and then continues with `afterLone_`.
    kFinish,       // Receives the block's last lines from the setter.
    kRowHead,      // Reads the head of a block of a table's first row, to count the columns.
    kRowGive,      // Passes a block of a row to the chooser without a line.
    kHeadInHand,   // Uses a head that the pager has already read into `head_`.
    kColumns,      // Reads the columns page of a table, with the head of the row's first block in `head_`.
  };
  using Remembered = KnownBlocks::Remembered;
  using Kept = KnownBlocks::Kept;

  // A table row.
  struct Row {
    bool known = false;
    bool sideBySide = false;             // False if the row is laid out in order.
    bool startsWithWidePicture = false;  // The next block is then kept with the picture.
    std::uint32_t first = 0;
    std::uint32_t last = 0;
    std::uint16_t columns = 0;
  };
  // The position of a block: in no cell, in a cell of an outermost table, or in
  // a cell of a table inside a cell.
  enum class InTable : std::uint8_t { kNo, kOuter, kDeeper };

  void OnLine(const TextLine& line) noexcept override;

  PagerStatus Begin(Job job, std::uint16_t pageHeight) noexcept;
  PagerStatus Fail(PagerStatus status) noexcept;
  void FailRead(epub::SegmentStatus status) noexcept;
  void Done() noexcept;

  // Begins to read and lay out a block.
  void StartBlock(std::uint32_t block) noexcept;
  // Clears the state of the current block, and makes `block` the current block.
  void ResetBlock(std::uint32_t block) noexcept;
  // Moves the segment reader to a block, and then continues with `then`.
  void GoTo(std::uint32_t block, Feed then) noexcept;
  // Handles the result of a step of that move.
  void Went(BlockCursor::Going going) noexcept;
  void FeedStep() noexcept;
  void StepBeforeHead() noexcept;
  void StepHead() noexcept;
  // Handles the head of the current block, in `head_`.
  void TakeHead() noexcept;
  void StepItems() noexcept;
  void GiveSetter(std::string_view& text, std::uint16_t style) noexcept;
  // Prepares to pass a picture's byte to the setter in `style`. If `loneHeight`
  // is not 0, the picture gets a separate line of that height.
  void GivePicture(std::uint16_t loneHeight, std::uint16_t style) noexcept;
  // Measures a picture that sets the height of its block's lines if `block` is
  // true, and otherwise gets a separate line. Starts the row again in order if
  // the picture is wider than its cell.
  void GiveSizedPicture(DeclaredPicture picture, bool block) noexcept;
  // Prepares to pass an inline picture that stays in its line of text.
  void GiveInline(DeclaredPicture picture) noexcept;
  // Begins the current block in the setter, with the widths of its lines.
  // Returns false if the setter fails.
  bool BeginSetter(TextMeasure* paragraph = nullptr) noexcept;
  // Finishes gathering the drop cap, requests its measures from the setting,
  // and begins the block in the setter. `capital` may be empty. Returns false
  // if the setter fails.
  bool SettleCapital(const Capital& capital) noexcept;
  // Reads the chapter's record of the current picture. `found` is false if
  // there is none. Returns false if the read failed.
  bool ReadPictureSize(epub::SegmentPicture& sized, bool& found) noexcept;

  // Passes a line of the current block to the work under way.
  void TakeLine(const ChapterLine& line) noexcept;
  // Ends the current block. `whole` is false if the pager stopped before the
  // block's end.
  void BlockOver(bool whole) noexcept;

  // Table rows.
  static InTable PlaceInTable(const epub::SegmentBlock& head) noexcept;
  // Finds the first block of the row and of the table that `block` is in.
  // Returns false if the block is in no cell, or if its record lacks these
  // blocks or holds values that no valid chapter has.
  static bool StartsOf(const epub::SegmentBlock& head, std::uint32_t block, std::uint32_t& row,
                       std::uint32_t& table) noexcept;
  // Returns whether `block` is in the current row.
  bool InRowInHand(const epub::SegmentBlock& head, std::uint32_t block) const noexcept;
  // Returns the remembered row that begins with block `first`, or null.
  const Row* RowAt(std::uint32_t first) const noexcept;
  // Returns the number of columns counted in the first row of the table that
  // begins with block `table`, or 0 if the pager does not remember it.
  std::uint16_t FirstRowColumns(std::uint32_t table) const noexcept;
  void RememberRow(const Row& row) noexcept;
  struct TableColumns;
  // Returns the remembered columns page of the table that begins with block
  // `table`, or null.
  const TableColumns* ColumnsOf(std::uint32_t table) const noexcept;
  void StepColumns() noexcept;
  // Handles the head of a block that may begin or be in a row. Returns false if
  // the pager continues with the current block, and true if it continues
  // elsewhere, such as at the row's first block.
  bool EnterRow() noexcept;
  // Begins to lay out a row side by side in `columns` columns. If `columns` is
  // 0, the pager first counts them. `inHand` is true if `head_` is the head of
  // the row's first block.
  void StartRow(std::uint32_t first, std::uint16_t columns, bool inHand) noexcept;
  // Begins the current row, or begins it again (CountColumns()), without
  // changing the block to return to if the row must be laid out in order.
  void LayOutRow(std::uint32_t first, std::uint16_t columns, bool inHand) noexcept;
  // Handles the head of a block that follows in the current row. Returns false
  // if the block is in the row, and true if the row has ended or starts again.
  bool RowHead() noexcept;
  // Counts the columns of a table's first row: StepRowHead() reads the head of
  // a block, PassRowBlock() moves to the next block, and RowScanned() ends the
  // count and begins to lay out the row. `whole` is false if the count stopped
  // before the row's end.
  void PassRowBlock() noexcept;
  void StepRowHead() noexcept;
  void RowScanned(bool whole) noexcept;
  // Starts the current row again with a count of its columns. The pager calls
  // this when its assumption of one column is not safe.
  void CountColumns() noexcept;
  // Starts the current row again in order, from the block that led to it.
  void RowInOrder() noexcept;
  // Computes the position and the width of the current block's lines in its
  // cell and, for the row's first block, the columns. Returns false if the
  // columns would be too narrow.
  bool MeasureCell() noexcept;
  // Stores a line of the current row, and stops the block if the row is too
  // high.
  void RowLine(ChapterLine line) noexcept;
  // Returns whether the current row is higher than the page, or has more lines
  // than there are records.
  bool RowTooHigh() const noexcept;
  // Ends a block of the current row.
  void RowBlockOver() noexcept;
  // Ends the current row, and passes it to the work under way.
  void RowOver() noexcept;
  // Continues the work with the block after the row.
  void GoOnAfterRow() noexcept;
  // On a page filled up: drops lines or whole rows from the top of the page
  // until `wanted` records are free.
  void MakeRoom(std::uint32_t wanted) noexcept;
  // On a page filled up: drops lines or whole rows from the top of the page
  // until the rest fit the page's height, or only one remains.
  void FitUp() noexcept;
  // Removes the first `records` records of the page, and moves the remaining
  // lines to the top of the page.
  void DropTop(std::uint32_t records) noexcept;
  // While the pager looks for a page's first line: passes a block of the row to
  // the chooser without a line, and GiveRow() passes the row's first block with
  // the line that represents the row.
  void StepRowGive() noexcept;
  void GiveRow() noexcept;
  // Returns the line that represents the current row to the page chooser.
  ChapterLine RowAsLine() const noexcept;
  // Returns the number of records of the first `lines` lines of a page, where a
  // row counts as one line.
  std::uint32_t RecordsOf(std::uint32_t lines) const noexcept;

  static PageLine PageLineOf(const ChapterLine& line, std::uint32_t tag) noexcept;
  // Begins an empty page to fill down from `first`.
  void ClearPageDown(ChapterPlace first) noexcept;
  void BeginFillingDown(ChapterPlace first) noexcept;
  // On a page filled down: offers a line to the chooser, and stores it if the
  // chooser accepts it. Otherwise keeps it for the next page.
  void Offer(const ChapterLine& line) noexcept;
  // On a page filled down: offers a line, or a row as one line, to the chooser.
  // Returns whether the chooser accepts it. If not, the page is over, and
  // `refused_` is its place. `forced` means that no record is free, so the
  // chooser must reject the line.
  bool OfferDown(const ChapterLine& line, bool forced) noexcept;
  // Keeps a line that did not fit on the page for the next page.
  void KeepBelow(const ChapterLine& line) noexcept;
  void FinishDown() noexcept;
  // Returns whether a page down from `first` can continue from the previous page.
  bool CanContinue(ChapterPlace first, std::uint16_t pageHeight) const noexcept;
  // Begins such a page with the lines kept for it, which may fill the page.
  void ContinueDown() noexcept;
  // While the pager looks for a page's first line: ends the current block in
  // the chooser, and continues with the block above it or finishes the search.
  void EndUpFindBlock() noexcept;
  void EndAboutFindBlock() noexcept;
  // Begins the next block upward that has lines above the page's end.
  void NextUpBlock() noexcept;
  void FinishUpFind() noexcept;
  // On a page filled up: adds the `records` records after the page's last
  // record to the page, and then calls FitUp(). The records hold `line`, or the
  // lines of the row that `line` represents. Each `top` is relative to the top
  // of `line`.
  void PlaceUp(std::uint32_t records, const ChapterLine& line) noexcept;
  // On a page filled up: returns whether the page ends with `block`, if the
  // pager has read all of it.
  bool UpFillEndsAt(std::uint32_t block) const noexcept;
  void FinishUpFill() noexcept;
  void FinishAboutFind() noexcept;

  epub::SegmentReader& reader_;
  ParagraphSetter& setter_;
  ParagraphSource* source_ = nullptr;
  TextMeasure& measure_;
  BlockSetting& setting_;
  std::span<ChapterLine> lines_;
  ChapterLineSink* sink_ = nullptr;
  PageFromTop top_;
  PageFromBottom bottom_;
  PageHolding holding_;

  PagerStatus status_ = PagerStatus::kOk;
  epub::SegmentStatus readerStatus_ = epub::SegmentStatus::kOk;
  ParagraphStatus setterStatus_ = ParagraphStatus::kOk;
  Job job_ = Job::kNone;
  StepWork step_;
  std::uint32_t blocksSet_ = 0;
  std::uint64_t charactersSet_ = 0;
  std::uint32_t headsRead_ = 0;
  std::uint32_t capitalsDropped_ = 0;
  std::uint32_t rowsFound_ = 0;
  std::uint32_t rowsSideBySide_ = 0;
  std::uint32_t rowsInOrder_ = 0;

  KnownBlocks known_;
  BlockCursor cursor_;
  Feed then_ = Feed::kIdle;  // The step after the cursor's move ends.

  // The current block.
  Feed feed_ = Feed::kIdle;
  std::uint32_t block_ = 0;
  epub::SegmentBlock head_;
  BlockMeasures measures_;
  std::array<std::uint16_t, kMostBeside> firstWidths_{};
  bool keptWithBefore_ = false;
  std::uint16_t spaceAbove_ = 0;
  std::uint16_t lineHeight_ = 0;
  std::uint16_t style_ = 0;
  std::string_view text_;           // The rest of the current text item, in the segment reader's page.
  std::string_view picture_;        // The rest of a picture's byte: one character, or none.
  std::uint16_t pictureStyle_ = 0;  // The style of that byte.
  bool somethingSeen_ = false;      // Whether the block has had text or a picture.
  bool pictureBlock_ = false;       // Whether the block's lines are as high as its picture.
  std::uint16_t pictureNumber_ = 0;
  epub::StyleLength pictureWidth_;
  epub::StyleLength pictureHeight_;
  std::uint32_t blockGiven_ = 0;  // The bytes of the block passed to the setter.
  std::uint32_t blockLines_ = 0;
  bool stop_ = false;  // Whether the work needs no more of the block.

  // The drop cap of the current block, if its record declares one.
  CapitalGatherer capital_;          // Its characters, and the style item that applies to them.
  std::uint16_t capitalStyle_ = 0;   // The measure's number for that style.
  std::string_view capitalText_;     // If it is laid out as text: the characters not yet passed to the setter.
  Feed afterCapital_ = Feed::kIdle;  // The step after those characters.
  std::uint8_t beside_ = 0;          // The number of lines beside it, or 0 if it is laid out as text.
  std::uint16_t droppedWidth_ = 0;   // How much narrower those lines are.
  std::uint32_t droppedBytes_ = 0;   // Its bytes, which the setter does not receive.
  // The latest line, if it may be the block's last. The pager holds it back
  // because the flags and the height of a last line can differ.
  bool hasHeld_ = false;
  ChapterLine held_;
  // Whether the next block continues the current block.
  bool carriedOn_ = false;
  // An inline picture that gets a separate line: its offset in the bytes
  // passed to the setter, and the height of its line.
  struct Lone {
    std::uint32_t at = 0;
    std::uint16_t height = 0;
  };
  std::array<Lone, kMostLonePictures> lone_{};
  std::uint8_t lones_ = 0;       // The number of these pictures in the block.
  std::uint8_t lonesLined_ = 0;  // The number whose lines the setter has returned.
  bool givingLone_ = false;      // Whether `picture_` is such a picture.
  // Whether the line of the last such picture is still open. The pager ends it
  // before the next byte that is neither a space nor a line feed, and then
  // continues with `afterLone_`.
  bool endAfterLone_ = false;
  Feed afterLone_ = Feed::kIdle;

  // The last entries read from the chapter's picture directory, including
  // pictures that have no entry. Reading the directory displaces the text in
  // the segment reader's buffer, and books often repeat a small icon.
  struct PictureEntry {
    epub::SegmentPicture file{.number = epub::kSegmentNoPicture};
    bool found = false;
  };
  std::array<PictureEntry, 4> pictures_{};
  std::uint8_t pictureNext_ = 0;

  // The rows that the pager remembers.
  std::array<Row, kRowsRemembered> rows_{};
  std::size_t rowNext_ = 0;
  // The number of columns counted in a table's first row, by the table's first
  // block.
  struct FirstRow {
    std::uint32_t first = Kept::kNoBlock;
    std::uint16_t columns = 0;
  };
  std::array<FirstRow, kFirstRowsRemembered> firstRows_{};
  std::size_t firstRowNext_ = 0;
  // The columns page of a table, by the table's first block. `count` is 0 if
  // the table has no columns page.
  struct TableColumns {
    std::uint32_t first = Kept::kNoBlock;
    std::uint8_t count = 0;
    std::array<epub::SegmentColumn, epub::kSegmentTableColumns> columns{};
  };
  std::array<TableColumns, kTablesRemembered> tables_{};
  std::size_t tableNext_ = 0;
  std::uint32_t rowTable_ = 0;  // The first block of the table of the current row.
  // The current row, which the pager is laying out side by side.
  bool inRow_ = false;
  Row row_;
  bool columnAssumed_ = false;  // Whether the pager assumes one column, and has not counted them.
  bool rowScanning_ = false;    // Whether the pager is counting its columns.
  std::uint32_t rowAt_ = 0;     // The block whose head the count reads next.
  bool headAfterRow_ = false;   // Whether `head_` is the head of the block after the row.
  std::uint32_t rowFrom_ = 0;   // The block that led to the row, from which a row in order starts.
  bool hasFromPlace_ = false;   // Whether `fromPlace_` is known.
  Kept fromPlace_;              // The location of `rowFrom_`.
  bool hasFromBefore_ = false;  // Whether `fromBefore_` is known.
  Remembered fromBefore_;       // The values that the previous block passes to `rowFrom_`.
  RowColumns rowColumns_;
  std::uint32_t rowRecord_ = 0;   // The record of its first line.
  std::uint32_t rowLines_ = 0;    // The number of its lines so far.
  std::uint32_t rowHeight_ = 0;   // The height of its highest cell so far.
  std::uint16_t rowGap_ = 0;      // The space above it.
  std::uint8_t rowFlags_ = 0;     // The flags of its first line that apply to the row.
  bool rowGoesInOrder_ = false;   // Whether it is too high (RowTooHigh()), or a cell cuts a word.
  std::uint16_t cellColumn_ = 0;  // The first column of the current cell.
  bool cellFirst_ = false;        // Whether the current block is the first in its cell.
  std::uint32_t cellHeight_ = 0;  // The height of the cell's lines so far.
  std::uint16_t cellLeft_ = 0;    // The left edge of the current block's lines (ChapterLine::left).
  std::uint16_t cellRoom_ = 0;    // Their width (ChapterLine::room).
  bool cellNarrows_ = false;      // Whether they are narrower than outside the cell.
  bool rowSeeking_ = false;       // The value of `seeking_` when the pager reached the row.
  bool rowGivenFirst_ = false;    // Whether the row holds the first block passed to the chooser.
  std::uint32_t toGive_ = 0;      // The number of its blocks still to pass to the chooser without a line.

  // The page being built.
  ChapterPage page_;
  std::uint16_t pageHeight_ = 0;
  ChapterPlace asked_;            // The place that the caller requested.
  std::uint32_t count_ = 0;       // The number of records in use.
  bool seeking_ = false;          // Whether the pager is still looking for the line that holds a place.
  bool hasPending_ = false;       // Whether `pending_` holds a line.
  ChapterLine pending_;           // The last line so far that begins at or before the place.
  bool over_ = false;             // Whether the page filled down has ended.
  bool hasRefused_ = false;       // Whether the chooser has rejected a line.
  ChapterPlace refused_;          // The place of that line.
  bool forced_ = false;           // The page is cut short (ChapterPage::cutShort).
  std::uint32_t firstGiven_ = 0;  // The first block passed to PageFromBottom or PageHolding.
  std::uint32_t limit_ = 0;       // The place in the current block where a page filled up ends.
  bool given_ = false;            // Whether the pager has passed a block to PageFromBottom.
  ChapterPlace fillFirst_;        // The place where the page begins.
  std::uint32_t toPass_ = 0;      // On a page filled up: the lines still to skip because there are too few records.
  std::uint32_t y_ = 0;           // On a page filled up: the height of its lines so far.
  bool pastAsked_ = false;        // Whether the page ends with a row that holds the requested place.
  ChapterPlace afterRow_;         // The place after that row.

  // The state after a page filled down, from which the next page can continue.
  //
  // The counts of uses of the objects that other code can use between two pages.
  struct Uses {
    std::uint32_t reader = 0;
    std::uint32_t setter = 0;
    std::uint32_t setting = 0;
    bool operator==(const Uses&) const noexcept = default;
  };
  Uses UsesNow() const noexcept {
    return {.reader = reader_.Uses(), .setter = setter_.Uses(), .setting = setting_.Uses()};
  }
  bool continues_ = false;       // Whether the next page can continue, if no count has changed.
  Uses uses_;                    // The counts at the end of the page.
  std::uint32_t below_ = 0;      // The number of lines kept below the page, in the records after `count_`.
  bool lostBelow_ = false;       // Whether a line below the page has no record.
  bool blockEnded_ = false;      // Whether the pager has laid out the whole of the current block.
  Feed nextFeed_ = Feed::kIdle;  // If not, the block's next step.
};

}  // namespace bn::layout
