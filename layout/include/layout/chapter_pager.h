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

// A chapter of a bundle in pages.
//
// This is where the segment reader (epub/segment.h), the paragraph setter and
// the page chooser meet. The pager reads a block, has the setter lay it out in
// lines, and passes the lines to a chooser, one block after another, until it
// has found the page: the page that begins with a line, filled down; the page
// that ends above a line, filled up; or the page shown when a chapter is
// entered at some place.
//
// The pager identifies a line by its block and by the character of the
// block that the line begins with, and a page by its first line. It counts
// characters as the segment counts them: a byte of text counts as one, and
// so does a picture among the words.
//
// The pager does not know what a block's record means on a page: how wide
// its lines are, how high they are, what space is above and below it, which
// face a run is in. The code that creates a pager passes it a BlockSetting
// to query (layout/block_setting.h), and the TextMeasure that the setter
// measures text with.
//
// How the pager reads a chapter:
//
//   - The pager finds a block through the chapter's index and reads it from
//     its head, and reads on from there to the block after it. It reaches a
//     block past the last one that the index lists by reading on from that
//     last one.
//   - The pager keeps the locations of a few blocks, so that it can return
//     to a block without the index: the location of each block whose head
//     it reads, and, at each lookup in the index, of the block after the one
//     it looks up and of the blocks before that one that the same index page
//     lists. So a page filled up, which goes to a block and then to the one
//     before it over and over, looks in the index once for many blocks.
//   - To lay out a block, the pager needs two things from the block before
//     it: whether that block is kept with the next, and the space after it.
//     The pager remembers them for the last few blocks whose heads it read,
//     and otherwise reads the head of the block before.
//   - The pager keeps nothing else of a block that it has laid out. For a
//     page that begins partway down a block, the pager lays out the block
//     from its start and skips the lines above the page's first line. It
//     lays out a page filled up twice: up from its end, to find where it
//     begins, and then down from there for its lines. Where filling it up
//     reaches a line that starts a page, the result is that line's page,
//     filled down.
//   - The pager passes a picture among the words to the setter as one byte,
//     kPictureByte. The setter puts nothing but text in a line, and this byte
//     stands for the picture there. The pager reads the size that the chapter
//     records for each such picture, in a step of its own. A picture that
//     does not stand on a line of its own (kMostLonePictures) is in the style
//     that the setting returns for it (BlockSetting::MeasureInline()), which
//     the measure counts as the picture's width (PictureStyle()); a picture
//     whose size the chapter does not record is in the style of the text
//     around it.
//   - In a block that is a picture (SegmentBlockKind::kPicture), if the
//     picture comes before any text, the lines are as high as the setting
//     returns for the picture.
//   - A block that produces no line (a rule, or a block of nothing but
//     spaces) becomes one empty line.
//   - Pages fill: a page may end after a paragraph's first line, and may
//     begin with its last (CSS's `orphans` and `widows` of one line each,
//     whatever a book sets). The pager keeps more together in three places.
//     In a heading, or a title that the book marks only by keeping it with
//     what follows, it keeps the second line with the first, and the last
//     line with the one before it. In a block that is kept with the one before
//     it, such as the one under a heading, it keeps the second line with the
//     first. In a block with a picture on a line of its
//     own, it keeps the last line with the one before it, and a picture that
//     is the second line with the first, so that a caption of one or two lines
//     is on the picture's page.
//   - The pager knows which line is the block's last only when the block
//     ends. The setter marks that line, as it marks a line that ends at a
//     forced break (TextLine::last), and the pager holds back a line with
//     that mark until the next line arrives or the block ends.
//   - The importer stores a paragraph longer than a block may be in blocks
//     that each continue the one before (epub::kBreakCarriesOn), and the
//     pager lays it out as one paragraph as far as it can while working one
//     block at a time. A block whose end records that the next block continues
//     it (SegmentItem::carriedOn) ends no paragraph: the setter chooses and
//     lays out its last line as any other line (ParagraphSetter::Finish())
//     and does not mark it last, and the pager does not keep it with the
//     line before, in a heading either. The first line of a block that continues another has no
//     space above it, whatever either block's record sets, and is kept with
//     the line before only where its own block keeps its lines together,
//     whatever the block before sets. The block's second line is not kept
//     with its first.
//     Where the last line of a heading, or of a block with a picture on a
//     line of its own, is kept with the line before, it is so even where that
//     line is in the block before.
//   - A drop cap. Where a block's record states that a number of its first
//     characters form one (epub::kBreakDropped), the pager queries the setting
//     for what the capital needs: how many of the block's first lines stand
//     beside it, and how much narrower it makes them. The pager then does
//     not pass the capital to the setter. The setter lays out the rest of
//     the block's text, with its first lines as wide as the block's later
//     lines less that amount (the first line has no indent, since the
//     capital stands where the line would begin). The pager records the
//     block's first line as beginning with the capital's characters, which
//     the code that draws the page puts beside the lines and not in the
//     first line. The pager keeps the lines beside the capital on one page,
//     each with the one before, and each line records how many of them there
//     are from it down (ChapterLine::beside). If a block has fewer lines
//     than its capital stands beside, the pager makes the block's last line
//     higher by the lines it lacks, with the text at the top, so that the
//     next block begins below the capital.
//
//     The capital is the block's first characters, as many as the record
//     states. A character is a byte and the bytes after it that continue it,
//     as many as the first byte indicates, three at the most. A style item
//     before the first of them is the style that the capital stands under. A
//     style item after the first character, a picture, or the block's end ends
//     the capital early. The pager gathers the capital with a CapitalGatherer
//     (layout/capital_gatherer.h). Where the setting reports that the capital
//     stands beside no line, or is as wide as the block's lines after the
//     first, the setter lays it out in the line with the rest, as the block's
//     text has it.
//
//     If a picture comes before any character, the picture is the capital (a
//     decorated initial). The pager reads the picture's size from the chapter
//     and queries the setting for what the picture needs, as it does for
//     characters, and lays out the block's lines in the same way. The picture
//     is one character of the block, the first of its first line, and the
//     pager does not pass its byte to the setter. Where the setting does not
//     drop the picture, the pager lays it out as any other picture.
//   - A line is at least one pixel high, whatever the setting returns.
//   - The pager lays out a row of a table side by side. A block in a cell
//     (epub::kBlockTable) records how many blocks back its row of the
//     outermost table begins, and where that table begins
//     (epub::kBlockTableStart). A row is the consecutive blocks that record
//     that their row begins at the same block, including the blocks of tables
//     inside its cells, and the pager reaches it from any of them through
//     the index. The pager lays out the row from its first block on, and the
//     row ends where a block's head records that the block is in no cell or in
//     another row.
//
//     A table has as many columns as the furthest that any cell of its first
//     row reaches, counting spans. A block after the first row records that
//     number (epub::BlockStyle::tableColumns), and for the first row the
//     pager reads the row's heads before laying it out. The columns share
//     the page's text width (BlockMeasures::pageWidth), less a gap between
//     each two (BlockMeasures::columnGap), by what their cells need or evenly
//     (ShareColumns()), and the pager places a cell further over in the last
//     column. The pager lays out each block in its cell's columns, with as
//     much of the block's own margins (which include its cell's padding)
//     inside them as leaves room for the columns' longest words (PlaceCell()),
//     and the blocks of a cell stand one below another in it. To a page, a row
//     is one line, as high as its highest cell, with the space above it and
//     the keep and page-start flags of its first block's first line. A page
//     breaks between rows, and a page's records hold every line of every cell
//     of the rows on it. Each record holds where its block's lines are in its
//     cell (ChapterLine::left, room), and the pager marks each record except
//     the row's first kLineSameRow. The pager drops no capital in a row laid
//     out side by side.
//
//     The pager lays out a row in order, one block below another as with any
//     other blocks, where its columns would be narrower than the setting's
//     narrowestColumn, where a table is inside one of its cells, where the
//     row is higher than the page, where it has more lines than there are
//     records for a page, where one of its cells holds a picture that is
//     wider than the cell, so that the cell would show it smaller than the
//     page would (DeclaredPicture::cellRoom), or where a line in one of its
//     cells cuts a word (TextLine::cut) and the block's lines are wider on the
//     page than in the cell. That picture is in a picture block, or among the
//     words on a line of its own. The pager sizes a picture that fits its cell
//     as on the page. It also lays out in order a block in a cell that does
//     not record where its row begins. Only the row itself, together with
//     what its blocks record about their table's first row, decides which way
//     the pager lays it out, so that every way of reaching a page agrees. If
//     the pager has begun a row side by side and must lay it out in order
//     after all, it starts again from the block that led it to the row, and
//     goes to that block the same way as before.
//
//     In a row laid out in order, a picture that begins a block after the
//     row's first, as a block that is a picture or on a line of its own, is
//     kept with the line before it: a plate stays on a page with a caption in
//     the cell before it. If the row starts with a picture too wide for
//     its cell, the next block stays with it too. In a row laid out side by
//     side, only the row's first line keeps its flags.
//
//     The pager reads the heads of a first row's blocks before laying the row
//     out only where the row may have several columns. Where the chapter's
//     directory shows that no cell of the table spans one column and is past
//     the first (epub::SegmentReader::MayHaveColumns()), the pager lays the
//     row out as one column, and counts the columns only if it comes to a cell
//     that spans several, or if the row begins with a picture. So a chapter
//     that stands inside one cell costs its first page no more reading than the
//     page holds. The pager also reads no more heads than one for each record
//     for a line, and one more: a row of more blocks than that has more lines
//     than there are records, and is laid out in order however many columns it
//     has.
//
// The pager returns a page as its lines, in records that the caller
// provides (layout/chapter_lines.h), and not as their text: the code that
// draws the page reads the text again. A page has no more lines than there
// are records. A page filled down ends where the records run out, as it
// would where the page was full. A page filled up begins with the first line
// that there is a record for. Both report this (ChapterPage::cutShort).
//
// A page of more than one line never exceeds the page's height, whatever
// bytes the chapter holds. The pager lays out a page filled up in two
// passes: the first seeks each block through the index, and the second
// reads the blocks in sequence. Where a damaged chapter's index holds a
// wrong offset for a block, the second pass can produce more lines than the
// first pass counted. The pager then drops lines from the top of the page
// until the remaining lines fit, and sets ChapterPage::cutShort.
//
// The pager works one step at a time. A step makes one call of the segment
// reader that reads, or one call of the setter that lays out text, and accepts
// the lines that call returns, which are no more than the breaker has nodes.
// For each of those lines, and for a line held back from the step before, the
// step makes one call of a chooser. Those calls bound their own work (a segment
// reader's call reads storage twice at the most; ParagraphSetter::
// MostWorkFor(); PageFromBottom visits no more entries than it was given).
// LastStep() reports what a step did.
//
// The caller may use the segment reader for anything else between one piece
// of work and the next, but not during one. Used by one task.

namespace bn::layout {

// How a piece of the pager's work has gone.
enum class PagerStatus : std::uint8_t {
  kOk = 0,
  kMisused,      // Called out of turn: while a piece of work is under way, or with a reader that has no chapter open.
  kNoMemory,     // Fewer records for lines than kMinLines, or fewer entries than the chooser works with.
  kBadHeight,    // A page of no height.
  kNoSuchBlock,  // A block that the chapter does not have.
  kReadFailed,   // The segment reader could not read the chapter: ReaderStatus() reports how.
  kSetFailed,    // The setter failed to begin a block: SetterStatus() reports why.
  kGivenUp,      // Abandoned before it finished (ChapterPager::GiveUp()).
};

// The name of a status, for diagnostics: "ok", "misused", ...
const char* PagerStatusName(PagerStatus status) noexcept;

// Receives a block's lines (ChapterPager::BeginLines()).
class ChapterLineSink {
 public:
  // Called for each line, in order. It must not call the pager.
  virtual void OnChapterLine(const ChapterLine& line) noexcept = 0;

 protected:
  ~ChapterLineSink() = default;  // Never destroyed through the interface.
};

// Optional measures for a complete, single-style paragraph. A null
// result keeps the setting's usual measure for the entire paragraph.
// The result must stay available until the next call or the pager stops.
class ParagraphSource {
 public:
  virtual TextMeasure* Prepare(std::string_view text, std::uint16_t style) noexcept = 0;

 protected:
  ~ParagraphSource() = default;
};

class ChapterPager final : private TextLineSink {
 public:
  // The byte that stands for a picture among a block's characters.
  static constexpr char kPictureByte = 0x1A;
  // How many pictures among a block's words stand on lines of their own at
  // most (PictureStandsAlone()). Those after them stay among the words, and
  // the setting holds them to the line's height.
  static constexpr std::size_t kMostLonePictures = 8;
  // The fewest records for lines that it works with.
  static constexpr std::size_t kMinLines = 8;
  // For how many blocks it remembers what the next block needs, and how many
  // blocks' locations it keeps (KnownBlocks).
  static constexpr std::size_t kBlocksRemembered = KnownBlocks::kBlocksRemembered;
  static constexpr std::size_t kPlacesKept = KnownBlocks::kPlacesKept;
  // For how many rows of tables it remembers their extent and how it laid
  // them out, and for how many tables' first rows it remembers how many
  // columns they reach.
  static constexpr std::size_t kRowsRemembered = 4;
  static constexpr std::size_t kFirstRowsRemembered = 4;
  // For how many tables it remembers the measures of their columns.
  static constexpr std::size_t kTablesRemembered = 4;
  // The most lines that stand beside a drop cap, and the most bytes a
  // capital has: three characters of four bytes each.
  static constexpr std::size_t kMostBeside = LineBreaker::kMaxFirstLines;
  static constexpr std::size_t kMostCapitalBytes = CapitalGatherer::kMostBytes;
  // The most characters that the pager lays out for a page and does not
  // show, in the blocks that the page's lines are in. The pager lays out a
  // block from its start and only as far as a page needs, and a block has
  // epub::kSegmentMostBlockCharacters at the most, a limit that the segment
  // reader enforces on every segment. When the pager fills a page down, it lays
  // out and does not show the text above the page's first line in that line's
  // block, and the text below its last line, in that line's block or, where the
  // last line ends its block, in the next block: two blocks' worth, however
  // long the paragraph is. When it fills a page up, or about a place, it finds
  // the page first and then fills it down, which lays out the page's own lines
  // twice and twice that amount besides. The pager also lays out, beyond these
  // amounts, lines kept together that move to the next page together, and a row
  // of a table that it lays out in order after it has laid the row out side by
  // side.
  static constexpr std::uint64_t kMostUnshownDown = 2ULL * epub::kSegmentMostBlockCharacters;
  static constexpr std::uint64_t kMostUnshown = 2 * kMostUnshownDown;

  // What a step did.
  struct StepWork {
    std::uint8_t readerCalls = 0;  // Calls of the segment reader that read.
    std::uint8_t setterCalls = 0;  // Calls of the setter that lay out text.
    std::uint32_t lines = 0;       // Lines accepted.
  };

  // `reader` has a chapter open whenever the caller requests any work.
  // `setter` lays out the blocks, with the memory it was given, and
  // `measure` is what it measures text with. `setting` answers what a block's
  // record means on a page. `entries` are for the chooser that fills a page
  // up, and `lines` are the records that the pager returns a page's lines
  // in. The caller owns all of them, keeps them alive for as long as the
  // pager is in use, and leaves the setter and the records alone while a
  // piece of work is under way.
  ChapterPager(epub::SegmentReader& reader, ParagraphSetter& setter, TextMeasure& measure, BlockSetting& setting,
               std::span<PageFromBottom::Entry> entries, std::span<ChapterLine> lines) noexcept;

  ChapterPager(const ChapterPager&) = delete;
  ChapterPager& operator=(const ChapterPager&) = delete;
  void UseParagraphSource(ParagraphSource* source) noexcept { source_ = source; }
  ~ChapterPager() = default;

  // Each of these begins a piece of work. The caller then calls Step(), and
  // Page() or the sink then has what was requested. `pageHeight` is the
  // height of a page.

  // Finds the page that begins with the line holding a place: the last line
  // of the block that begins at or before that many characters into it.
  [[nodiscard]] PagerStatus BeginDown(ChapterPlace first, std::uint16_t pageHeight) noexcept;
  // Finds the page that ends with the last line that begins before a place:
  // for the place where a line begins, the line above it; for the chapter's
  // end, the chapter's last line.
  [[nodiscard]] PagerStatus BeginUp(ChapterPlace before, std::uint16_t pageHeight) noexcept;
  // Finds the page shown when a chapter is entered at a place: it begins
  // with the line holding the place, or a little above it where that line
  // is kept with the lines before it (PageHolding).
  [[nodiscard]] PagerStatus BeginAbout(ChapterPlace place, std::uint16_t pageHeight) noexcept;
  // Passes the lines of one block to `sink`, each as soon as the pager knows
  // it. `sink` must stay alive until the work is over. The lines' `top` is
  // meaningless. The pager lays out a block of a row of a table as it would
  // on pages `pageHeight` high.
  [[nodiscard]] PagerStatus BeginLines(std::uint32_t block, ChapterLineSink& sink, std::uint16_t pageHeight) noexcept;

  // Does the next step of the work under way. Returns true if there is more
  // to do, false once the work is over: Status() reports how it ended.
  [[nodiscard]] bool Step() noexcept;
  PagerStatus Status() const noexcept { return status_; }
  // Abandons the piece of work under way, if there is one. The work ends
  // with kGivenUp, as a piece of work that failed between two steps ends,
  // and the caller may then begin another. The pager keeps what it
  // remembers of blocks.
  void GiveUp() noexcept;
  // How the segment reader failed, after kReadFailed, and the setter after
  // kSetFailed.
  epub::SegmentStatus ReaderStatus() const noexcept { return readerStatus_; }
  ParagraphStatus SetterStatus() const noexcept { return setterStatus_; }

  // The page that was requested, once the work has ended with kOk, and its
  // lines. They remain valid until the next piece of work begins.
  const ChapterPage& Page() const noexcept { return page_; }
  std::span<const ChapterLine> Lines() const noexcept { return lines_.first(page_.lines); }

  // The chapter's end, as a place.
  ChapterPlace End() const noexcept { return {.block = reader_.Blocks(), .into = 0}; }

  // Forgets what the pager remembers of blocks. The caller calls it when the
  // segment reader has another chapter open, or the setting returns different
  // measures than it did.
  void Forget() noexcept;

  // What the last step did.
  const StepWork& LastStep() const noexcept { return step_; }
  // What the pager has done since it was created: blocks passed to the
  // setter, and the characters of them that it passed, which are more than
  // the pages hold wherever the pager laid out a block from its start for a
  // page further down it, or laid it out twice; heads read only for what a
  // block passes to the next block; blocks reached through the index, and
  // through a kept location; blocks read through on the way to another
  // block; and blocks laid out with a drop cap beside their first lines.
  std::uint32_t BlocksSet() const noexcept { return blocksSet_; }
  std::uint64_t CharactersSet() const noexcept { return charactersSet_; }
  std::uint32_t HeadsRead() const noexcept { return headsRead_; }
  std::uint32_t BlocksFound() const noexcept { return cursor_.BlocksFound(); }
  std::uint32_t BlocksKnown() const noexcept { return cursor_.BlocksKnown(); }
  std::uint32_t BlocksPassed() const noexcept { return cursor_.BlocksPassed(); }
  std::uint32_t CapitalsDropped() const noexcept { return capitalsDropped_; }
  // Rows of tables laid out that the pager did not remember; and rows laid
  // out side by side and in order, each time the pager lays one out.
  std::uint32_t RowsFound() const noexcept { return rowsFound_; }
  std::uint32_t RowsSideBySide() const noexcept { return rowsSideBySide_; }
  std::uint32_t RowsInOrder() const noexcept { return rowsInOrder_; }

 private:
  enum class Job : std::uint8_t {
    kNone,
    kDown,       // Filling a page down.
    kUpFind,     // Filling a page up: finding where it begins,
    kUpFill,     // and then its lines.
    kAboutFind,  // Finding where the page about a place begins.
    kLines,
  };
  // How far the pager has got in reading and laying out the current block.
  enum class Feed : std::uint8_t {
    kIdle,
    kGoing,       // Going to a block (BlockCursor).
    kBeforeHead,  // The head of the block before, for what it passes to this block.
    kHead,        // This block's head.
    kFirstItem,   // Only plain text can switch faces.
    kFace,        // Check for the block end before choosing the face.
    kItems,       // Its items, one after another.
    kCapital,     // Passing a capital that is not dropped to the setter.
    kParagraph,   // Gathering adjacent text before offering it to the source.
    kText,        // Passing the block's text to the setter.
    // Reading the size of a picture: one that is the block's drop cap, one
    // that its lines are as high as, or one among its words.
    kPictureSize,
    kPictureByte,
    // Ending the line before a picture that stands on a line of its own, and
    // after it, before whatever comes next (afterLone_).
    kLoneBefore,
    kLoneAfter,
    kFinish,      // The setter is returning the last lines.
    kRowHead,     // The head of a block of a row, for where the row ends and how far its cells reach.
    kRowGive,     // Going up: passing each of a row's blocks after its first to the chooser with no line.
    kHeadInHand,  // Using the head of the block after a row, which the pager read to find where the row ended.
    kColumns,     // Reading the measures of a table's columns, for the row whose first block's head is held.
  };
  // What a block passes to the next block, and where a block is in the
  // chapter's segment.
  using Remembered = KnownBlocks::Remembered;
  using Kept = KnownBlocks::Kept;

  // A row of a table: its blocks, and how the pager lays it out.
  struct Row {
    bool known = false;
    bool sideBySide = false;             // Laid out side by side; false if in order.
    bool startsWithWidePicture = false;  // Keep the following block with it.
    std::uint32_t first = 0;
    std::uint32_t last = 0;
    std::uint16_t columns = 0;
  };
  // Where a block is, as far as rows are concerned: in no cell, in a cell of
  // a table that is in no cell, or in a cell of a deeper table.
  enum class InTable : std::uint8_t { kNo, kOuter, kDeeper };

  void OnLine(const TextLine& line) noexcept override;

  PagerStatus Begin(Job job, std::uint16_t pageHeight) noexcept;
  PagerStatus Fail(PagerStatus status) noexcept;
  void FailRead(epub::SegmentStatus status) noexcept;
  void Done() noexcept;

  // Begins reading and laying out a block; and forgets what the pager held
  // of the block before.
  void StartBlock(std::uint32_t block) noexcept;
  void ResetBlock(std::uint32_t block) noexcept;
  // Goes to a block, and then on to `then`; and acts on how going there
  // stands.
  void GoTo(std::uint32_t block, Feed then) noexcept;
  void Went(BlockCursor::Going going) noexcept;
  void FeedStep() noexcept;
  void StepBeforeHead() noexcept;
  void StepHead() noexcept;
  // Acts on the head of the current block, which the pager has read.
  void TakeHead() noexcept;
  void StepItems() noexcept;
  void GiveSetter(std::string_view& text, std::uint16_t style) noexcept;
  // Passes the setter the byte that stands for a picture among the words, in
  // `style`: on a line of its own, as high as `loneHeight`, where that is not
  // 0.
  void GivePicture(std::uint16_t loneHeight, std::uint16_t style) noexcept;
  // Measures a picture block or a picture alone on its line. Restarts
  // the row in order if the picture would be wider than its cell.
  void GiveSizedPicture(DeclaredPicture picture, bool block) noexcept;
  // Passes the setter a picture among the words that does not stand on a
  // line of its own, in the style that the setting returns for it.
  void GiveInline(DeclaredPicture picture) noexcept;
  // Begins laying out the current block, with its lines as wide as the
  // record and the capital leave them. Returns false if the setter fails.
  bool BeginSetter(TextMeasure* paragraph = nullptr) noexcept;
  // Called once the capital is known, as much of it as there is: requests
  // its measures from the setting, unless it has no characters and is no
  // picture, and begins laying out the block. Returns false if that failed.
  bool SettleCapital(const Capital& capital) noexcept;
  // Reads from the chapter what it records about the picture that the pager
  // is at, if the picture is one of the book's. Returns false if the read
  // failed.
  bool ReadPictureSize(epub::SegmentPicture& sized, bool& found) noexcept;

  // Accepts a line of the current block; and ends the block, either read to
  // its end or left at a line after which no more of it is wanted.
  void TakeLine(const ChapterLine& line) noexcept;
  void BlockOver(bool whole) noexcept;

  // Rows of tables.
  static InTable PlaceInTable(const epub::SegmentBlock& head) noexcept;
  // Finds where the row and the table of the block whose head this is
  // begin. Returns false for a block in no cell, for one that does not record
  // them, and for one whose record is impossible.
  static bool StartsOf(const epub::SegmentBlock& head, std::uint32_t block, std::uint32_t& row,
                       std::uint32_t& table) noexcept;
  // Whether the block whose head this is belongs to the row being laid out
  // side by side.
  bool InRowInHand(const epub::SegmentBlock& head, std::uint32_t block) const noexcept;
  // Looks up a remembered row by its first block.
  const Row* RowAt(std::uint32_t first) const noexcept;
  // How many columns the first row of the table that begins with a block
  // reaches, if that is remembered; 0 if not.
  std::uint16_t FirstRowColumns(std::uint32_t table) const noexcept;
  void RememberRow(const Row& row) noexcept;
  // The measures of the columns of the table that begins with a block, if
  // remembered; and the step that reads them for the current row.
  struct TableColumns;
  const TableColumns* ColumnsOf(std::uint32_t table) const noexcept;
  void StepColumns() noexcept;
  // Called once the pager has read the current block's head. Returns false
  // if the pager lays out the block as any other block, and true if the work
  // goes another way (laying out the block's row from its first block).
  bool EnterRow() noexcept;
  // Lays out a row side by side, from its first block, in `columns`
  // columns. With 0 columns, the pager first reads the row's heads to find
  // how far its cells reach. `inHand` is true where the pager holds the
  // first block's head and lays out the row from it.
  void StartRow(std::uint32_t first, std::uint16_t columns, bool inHand) noexcept;
  // The part of StartRow() that begins with the row's first block, called
  // again where the row is laid out again (CountColumns()).
  void LayOutRow(std::uint32_t first, std::uint16_t columns, bool inHand) noexcept;
  // Called once the pager has read a block's head while laying out a row
  // side by side. Returns false if the block belongs in a cell of the row,
  // and true if the row ended before it or must be laid out in order.
  bool RowHead() noexcept;
  // Reads the heads of the table's first row, to where the row ends or has
  // more blocks than there are records for lines, to find how far its cells
  // reach; and then lays out the row. `whole` is true where the row ended.
  void PassRowBlock() noexcept;
  void StepRowHead() noexcept;
  void RowScanned(bool whole) noexcept;
  // Counts the columns of a row that the pager took to have one, and lays out
  // the row again. Called where the number matters: at a cell that reaches
  // further, and at a picture that the row begins with, which keeps the next
  // block with it if it is wider than its cell.
  void CountColumns() noexcept;
  void RowInOrder() noexcept;
  // For a block of the row being laid out side by side: works out how wide
  // the current block's lines are, and where (PlaceCell()). Returns false if
  // the row's columns would be too narrow, which the row's first block decides
  // when the pager shares out the columns (ShareColumns()).
  bool MeasureCell() noexcept;
  // Takes a line of the row, and stops the block at the line that makes the
  // row too high to lay out side by side (RowTooHigh()).
  void RowLine(ChapterLine line) noexcept;
  bool RowTooHigh() const noexcept;
  // Ends a block of the row being laid out side by side; and ends the row.
  void RowBlockOver() noexcept;
  void RowOver() noexcept;
  // Continues the work with the block after the row.
  void GoOnAfterRow() noexcept;
  // Filling a page up: drops lines from the top of the page, one line (as
  // pages are chosen) at a time, until `wanted` more records are free.
  void MakeRoom(std::uint32_t wanted) noexcept;
  // Drops lines from the top of the page being filled up until the
  // remaining lines fit the page's height, or one line remains.
  void FitUp() noexcept;
  // Removes the first `records` records of the page being filled up, and
  // recomputes the top of each remaining line from the new first line.
  void DropTop(std::uint32_t records) noexcept;
  // Going up: passes the row's blocks after its first to the chooser with
  // no line, one block a step, and then its first block with the row's line.
  void StepRowGive() noexcept;
  void GiveRow() noexcept;
  // The line that a row laid out side by side counts as in choosing pages.
  ChapterLine RowAsLine() const noexcept;
  // How many records the first `lines` lines of a page use, where the
  // lines are counted as pages are chosen.
  std::uint32_t RecordsOf(std::uint32_t lines) const noexcept;

  static PageLine PageLineOf(const ChapterLine& line, std::uint32_t tag) noexcept;
  void BeginFillingDown(ChapterPlace first) noexcept;
  // Going down: offers a line to the page, and stores it if the page takes
  // it. If the page refuses it, the pager reads no more of the block.
  void Offer(const ChapterLine& line) noexcept;
  // Going down: offers the page a line, or a row as one line, and returns
  // true if the page takes it. With `forced`, no record is free to store it
  // in, and the pager offers it as one that cannot fit. If the page refuses
  // it, the pager marks the page as over and records where the next page
  // begins. It also records whether the page is cut short: whether the page
  // would have taken the line if a record had been free.
  bool OfferDown(const ChapterLine& line, bool forced) noexcept;
  void FinishDown() noexcept;
  // Finding where a page above a place begins, and where a page about a
  // place begins: ends the current block in the chooser, and goes on to the
  // block above it, or finishes.
  void EndUpFindBlock() noexcept;
  void EndAboutFindBlock() noexcept;
  void NextUpBlock() noexcept;
  void FinishUpFind() noexcept;
  // Filling a page up: places the `records` records that follow the page's
  // last record below the page's lines. They hold `line`, or the lines of a
  // row that counts as `line`, and each record's `top` already holds its
  // offset from the top of `line`. Then drops lines from the top of the page
  // until the rest fit (FitUp()).
  void PlaceUp(std::uint32_t records, const ChapterLine& line) noexcept;
  // Filling a page up: whether the page ends with `block`, once the pager has
  // read all of it.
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

  // Reading: where the segment reader is, and how the pager goes to a block;
  // and what the pager does once it is there.
  KnownBlocks known_;
  BlockCursor cursor_;
  Feed then_ = Feed::kIdle;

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
  std::string_view text_;           // What is left of the current text item. It points into the segment reader's page.
  std::string_view picture_;        // What is left of the byte that stands for a picture,
  std::uint16_t pictureStyle_ = 0;  // and the style it is in.
  bool somethingSeen_ = false;      // Text or a picture has appeared in the block.
  bool pictureBlock_ = false;       // The block is a picture, and its lines are as high as it.
  std::uint16_t pictureNumber_ = 0;
  epub::StyleLength pictureWidth_;
  epub::StyleLength pictureHeight_;
  std::uint32_t blockGiven_ = 0;  // How many bytes of the block the pager has passed to the setter.
  std::uint32_t blockLines_ = 0;
  bool stop_ = false;  // A line showed that no more of the block is wanted.

  // The capital that the current block begins with, if its record states it
  // has one.
  CapitalGatherer capital_;          // Its characters and the style item they stand under,
  std::uint16_t capitalStyle_ = 0;   // and the measure's number for that.
  std::string_view capitalText_;     // Not dropped: what is left of it to pass to the setter,
  Feed afterCapital_ = Feed::kIdle;  // and what comes after that.
  std::uint8_t beside_ = 0;          // Dropped: how many lines stand beside it,
  std::uint16_t droppedWidth_ = 0;   // how much narrower they are,
  std::uint32_t droppedBytes_ = 0;   // and how many bytes the pager did not pass to the setter.
  // The latest line that may be the block's last, held back until the pager
  // knows: a line beside the capital, or one that the setter marks as ending
  // at a forced break or with the block.
  bool hasHeld_ = false;
  ChapterLine held_;
  // The block's end records that the next block continues it.
  bool carriedOn_ = false;
  // The pictures among the block's words that stand on lines of their own:
  // where each is among the bytes passed to the setter, and how high its line
  // is; how many there are, and how many of their lines the setter has
  // returned. Whether the picture whose byte the pager is passing is one; and
  // whether the line after the last one is yet to be ended, which the pager
  // does before the next byte that is neither a space nor a line feed, and
  // what it then goes on to.
  struct Lone {
    std::uint32_t at = 0;
    std::uint16_t height = 0;
  };
  std::array<Lone, kMostLonePictures> lone_{};
  std::uint8_t lones_ = 0;
  std::uint8_t lonesLined_ = 0;
  bool givingLone_ = false;
  bool endAfterLone_ = false;
  Feed afterLone_ = Feed::kIdle;

  // Reading the picture directory displaces the reader's text. Remember a
  // few entries for recurring icons, including absent and unsized files.
  struct PictureEntry {
    epub::SegmentPicture file{.number = epub::kSegmentNoPicture};
    bool found = false;
  };
  std::array<PictureEntry, 4> pictures_{};
  std::uint8_t pictureNext_ = 0;

  // Remembered rows of tables.
  std::array<Row, kRowsRemembered> rows_{};
  std::size_t rowNext_ = 0;
  // Tables' first rows, by the table's first block: how many columns their
  // cells reach, as the pager found by reading the first row's heads.
  struct FirstRow {
    std::uint32_t first = Kept::kNoBlock;
    std::uint16_t columns = 0;
  };
  std::array<FirstRow, kFirstRowsRemembered> firstRows_{};
  std::size_t firstRowNext_ = 0;
  // Tables, by their first block: the measures of their columns, as the
  // chapter's columns page records them; none, where it has none.
  struct TableColumns {
    std::uint32_t first = Kept::kNoBlock;
    std::uint8_t count = 0;
    std::array<epub::SegmentColumn, epub::kSegmentTableColumns> columns{};
  };
  std::array<TableColumns, kTablesRemembered> tables_{};
  std::size_t tableNext_ = 0;
  std::uint32_t rowTable_ = 0;  // The first block of the table of the current row.
  // The row laid out side by side that the current block belongs to.
  bool inRow_ = false;
  Row row_;
  bool columnAssumed_ = false;    // The pager took it to have one column, and has not counted its columns.
  bool rowScanning_ = false;      // The pager is reading its heads for how far its cells reach,
  std::uint32_t rowAt_ = 0;       // the block whose head it is reading.
  bool headAfterRow_ = false;     // The held head is that of the block after the row.
  std::uint32_t rowFrom_ = 0;     // The block whose head led to the row, the location the pager began it from,
  bool hasFromPlace_ = false;     //
  Kept fromPlace_;                //
  bool hasFromBefore_ = false;    // and what the block before it passed to it.
  Remembered fromBefore_;         //
  RowColumns rowColumns_;         // Its columns.
  std::uint32_t rowRecord_ = 0;   // The record its first line is in, and how many lines it has.
  std::uint32_t rowLines_ = 0;    //
  std::uint32_t rowHeight_ = 0;   // How high its highest cell is so far,
  std::uint16_t rowGap_ = 0;      // the space above it,
  std::uint8_t rowFlags_ = 0;     // and the flags it keeps from its first line.
  bool rowGoesInOrder_ = false;   // It is too high (RowTooHigh()), or a cell cuts a word.
  std::uint16_t cellColumn_ = 0;  // The current cell: its column,
  bool cellFirst_ = false;        // whether the current block is its first,
  std::uint32_t cellHeight_ = 0;  // and how far down its lines reach so far.
  std::uint16_t cellLeft_ = 0;    // Where the current block's lines are, and how wide.
  std::uint16_t cellRoom_ = 0;    //
  bool cellNarrows_ = false;      // They are narrower than on the page.
  bool rowSeeking_ = false;       // The work was seeking a place when it reached the row,
  bool rowGivenFirst_ = false;    // or, going up, the row is the first block passed;
  std::uint32_t toGive_ = 0;      // and how many of its blocks remain to be passed with no line.

  // The page being built.
  ChapterPage page_;
  std::uint16_t pageHeight_ = 0;
  ChapterPlace asked_;            // The place the work was begun with.
  std::uint32_t count_ = 0;       // Records in use.
  bool seeking_ = false;          // The pager is still looking for the line holding a place:
  bool hasPending_ = false;       // the last line that began at or before it,
  ChapterLine pending_;           // so far.
  bool over_ = false;             // Filling down: a line was rejected,
  bool hasRefused_ = false;       // which was this one,
  ChapterPlace refused_;          //
  bool forced_ = false;           // because the records ran out.
  std::uint32_t firstGiven_ = 0;  // Going up: the first block passed to the chooser,
  std::uint32_t limit_ = 0;       // and how much of the current block the pager passes.
  bool given_ = false;
  ChapterPlace fillFirst_;    // Filling a page found by going up: its first line,
  std::uint32_t toPass_ = 0;  // how many lines there are no records for,
  std::uint32_t y_ = 0;       // and how far down the lines so far reach;
  bool pastAsked_ = false;    // and whether its last line is a row that holds the requested place,
  ChapterPlace afterRow_;     // so that the page ends before the place after the row.
};

}  // namespace bn::layout
