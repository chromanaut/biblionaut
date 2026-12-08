#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "epub/segment.h"
#include "layout/hyphenator.h"
#include "layout/page_chooser.h"
#include "layout/paragraph_setter.h"

// A chapter of a bundle in pages.
//
// This is where the reader of a chapter's segment (epub/segment.h), the
// paragraph setter and the page chooser meet. It reads a block, has it set
// in lines, and gives the lines to a chooser, a block after another, until
// a page is known: the page that begins with a line, filled down; the page
// that ends above a line, filled up; or the page a chapter entered at some
// place is shown.
//
// A line is known by its block and by the character of the block it begins
// with, and a page by its first line. Characters are counted as the
// segment counts them: a byte of text is one, and so is a picture among
// the words.
//
// What it does not know is what a block's record comes to on a page: how
// wide its lines are, how high, what space is above and below, which face
// a run is in. Whoever makes one gives it a BlockSetting to ask, and the
// TextMeasure the setter measures text with.
//
// How a chapter is read:
//
//   - A block is found by the chapter's index and read from its head, and
//     the block after it is read on from there. A block past the last the
//     index has is come to by reading on from that one.
//   - Where a block is, is kept for a few blocks, so that a block is gone
//     to again without the index: for each block whose head is read, and,
//     at each look in the index, for the block after the one looked for
//     and those before it that the same page of the index has. So a page
//     filled up, which goes to a block and then to the one before it over
//     and over, looks in the index once for many blocks.
//   - To set a block, two things are wanted of the block before it: whether
//     that one is kept with the next, and the space after it. They are
//     remembered for the last few blocks whose heads were read, and
//     otherwise the head of the block before is read for them.
//   - Nothing else is kept of a block that has been set. A page that
//     begins part of the way down a block has the block set from its
//     start, and the lines above the page's first passed over. A page
//     filled up is set twice: up from its end, to find where it begins,
//     and then down from there for its lines; where filling it up comes
//     to a line that starts a page, it is that line's page, filled down.
//   - A picture among the words is given to the setter as one byte,
//     kPictureByte, in the style of the text about it: the setter puts
//     nothing but text in a line, and this stands for the picture until it
//     does.
//   - In a block that is a picture (SegmentBlockKind::kPicture), if the
//     picture comes before any text, the lines are as high as the setting
//     says the picture is.
//   - A block that comes to no line (a rule, a block of nothing but
//     spaces) is one line with nothing on it.
//   - No page ends after a block's first line, nor begins with its last:
//     the second line is kept with the first, and the last with the one
//     before it. So a paragraph is not left with one line at the foot of a
//     page, nor one at the top of the next (two lines of each, as CSS has
//     `orphans` and `widows` unless a book says otherwise), and a block of
//     three lines or fewer is on one page. Which line is the block's last
//     is known when the block ends: the setter marks it, as it marks a
//     line the text asked to end (TextLine::last), and such a line is kept
//     back until the line after it comes or the block ends.
//   - A paragraph longer than a block may be is in blocks that carry it on
//     (epub::kBreakCarriesOn), and is set as one paragraph as far as that
//     can be done a block at a time. A block whose end says the next
//     carries it on (SegmentItem::carriedOn) ends no paragraph: its last
//     line is chosen and set as any other line is (ParagraphSetter::
//     Finish()), is not marked last, and is not kept with the line before.
//     The first line of a block that carries on another has no space above
//     it, whatever either block says, and is kept with the line before only
//     where the block keeps its lines together, whatever the block before
//     asks; its second line is not kept with its first; and its last line,
//     where the paragraph ends, is kept with the line before even where
//     that is the block before's.
//   - A capital that is dropped. Where a block's record says that so many
//     of its first characters are one (epub::kBreakDropped), the setting is
//     asked what it comes to: how many of the block's first lines stand
//     beside it, and how much narrower they are for it. The capital is then
//     on no line as the setter has lines: the rest of the block's text is
//     set, its first lines as wide as the block's lines after them less
//     that much (the first line has no indent: the capital stands where it
//     would begin), and the block's first
//     line is said to begin with the capital's characters, which whoever
//     draws it puts beside the lines and not in the first. The lines beside
//     it are kept on one page, each with the one before, and each says how
//     many of them there are from it down (ChapterLine::beside). A block
//     with fewer lines than its capital stands beside has its last line
//     made as high as the lines it lacks, the text at the top of it, so
//     that the block after begins below the capital.
//
//     The capital is the block's first characters, as many as the record
//     says: a character is a byte and the bytes after it that go on with
//     it, as many as it says it has, three at the most. A style item
//     before the first of them is the style they stand under; a style item
//     after the first, a picture, or the block's end, ends the capital
//     early. With no character before a picture there is none: a picture
//     that a book drops is in the line, as any picture among the words is.
//     Where the setting says the capital stands beside no line, or is as
//     wide as the block's lines after its first, it is set in the line with
//     the rest, as the block's text has it.
//   - A line is a pixel high at the least, whatever the setting says.
//   - A row of a table is set side by side. A block in a cell
//     (epub::kBlockTable) says how many blocks back its row of the outermost
//     table begins, and that table (epub::kBlockTableStart): a row is the
//     blocks one after another that say it begins at the same block, those
//     in tables inside its cells among them, and is gone to from any of
//     them by the index. It is set from its first block on, and ends where
//     a block's head says it is of no cell or of another row.
//
//     A table has as many columns as the furthest any cell of its first row
//     reaches, spans counted: a block after the first row says how many
//     (epub::BlockStyle::tableColumns), and the first row's heads are read
//     for it before that row is set. The columns share the page's text
//     (BlockMeasures::pageWidth) evenly, less a gap between each two
//     (BlockMeasures::columnGap), and a cell further over is in the last.
//     Each block is set in its cell's columns, its own margins (its cell's
//     padding among them) taken inside them unless they leave no room, and
//     the blocks of a cell are one below another in it. To a page, a row is one line, as high as its highest
//     cell, with the space above and what is kept of its first block's
//     first line: a page breaks between rows, and a page's records hold
//     every line of every cell of the rows on it, each saying where its
//     block's lines are in its cell (ChapterLine::left, room), each but the row's first marked
//     kLineSameRow. A capital is not dropped in a row set side by side.
//
//     A row is set in order, a block below another as any other blocks
//     are, where its columns would be narrower than the setting's
//     narrowestColumn, where a table is inside one of its cells, where it
//     is higher than the page, or where it has more lines than there are
//     records for a page; and so is a block in a cell that does not say
//     where its row begins. Which way a row is set is decided by the row
//     alone, with what its blocks say of their table's first row, so that
//     every way to a page agrees. A row begun side by side and set in order
//     after all is begun again from the block that came to it, which is
//     gone to as it was before.
//
// A page is given as its lines, in records the caller provides, and not as
// their text: whoever draws the page reads the text again. A page has no
// more lines than there are records. One filled down ends where they run
// out, as it would where the page was full; one filled up begins with the
// first line there is a record for; and both say so (ChapterPage::cutShort).
//
// A page of more than one line never exceeds the page's height, whatever
// bytes the chapter holds. The pager lays out a page filled up in two
// passes: the first seeks each block through the index, and the second
// reads the blocks in sequence. Where a damaged chapter's index holds a
// wrong offset for a block, the second pass can produce more lines than the
// first pass counted. The pager then drops lines from the top of the page
// until the remaining lines fit, and sets ChapterPage::cutShort.
//
// The work is done a step at a time. A step makes one call of the reader
// that reads, or one call of the setter that sets, and takes in the lines
// that call gives out, which are no more than the breaker has nodes: for
// each of them, and for a line kept back from the step before, one call of
// a chooser. What those calls do is theirs to bound
// (a reader's call reads storage twice at the most; ParagraphSetter::
// MostWorkFor(); PageFromBottom goes over no more entries than it was
// given). LastStep() says what a step did.
//
// The reader may be used for anything else between one piece of work and
// the next, and not during one. Used by one task.

namespace bn::layout {

// How a piece of the pager's work has gone.
enum class PagerStatus : std::uint8_t {
  kOk = 0,
  kMisused,      // Asked for out of turn: while a piece of work is under way, or of a reader that has no chapter open.
  kNoMemory,     // Fewer records for lines than kMinLines, or fewer entries than the chooser works with.
  kBadHeight,    // A page of no height.
  kNoSuchBlock,  // A block the chapter has not.
  kReadFailed,   // The reader could not read the chapter: ReaderStatus() says how.
  kSetFailed,    // The setter would not begin a block: SetterStatus() says why.
  kGivenUp,      // Given up before it was over (ChapterPager::GiveUp()).
};

// The name of a status, for diagnostics: "ok", "misused", ...
const char* PagerStatusName(PagerStatus status) noexcept;

// A place in a chapter: a block, and so many characters into it. A line is
// the place it begins at. The block after a chapter's last, with no
// characters, is the chapter's end.
struct ChapterPlace {
  std::uint32_t block = 0;
  std::uint32_t into = 0;

  bool operator==(const ChapterPlace&) const noexcept = default;
};

// What is true of a line (ChapterLine::flags).
inline constexpr std::uint8_t kLineKept = 1U << 0U;      // It is kept with the line before it.
inline constexpr std::uint8_t kLineStarts = 1U << 1U;    // It starts a page, whatever is above it.
inline constexpr std::uint8_t kLineHyphen = 1U << 2U;    // A hyphen is shown at its end.
inline constexpr std::uint8_t kLineLast = 1U << 3U;      // It ends its paragraph, or where the text asked.
inline constexpr std::uint8_t kLineOverfull = 1U << 4U;  // It is wider than its block's lines may be.
inline constexpr std::uint8_t kLineFirst = 1U << 5U;     // It is its block's first line.
// It is in the same row of a table as the line before it, and with it one
// line as pages are chosen: its `top` is its own all the same.
inline constexpr std::uint8_t kLineSameRow = 1U << 6U;

// One line of a chapter. 32 bytes.
struct ChapterLine {
  std::uint32_t block = 0;
  // The characters of the block that are on it: from `begin` up to, and
  // not including, `end`, as TextLine has them.
  std::uint32_t begin = 0;
  std::uint32_t end = 0;
  // How wide they are, as the measure has it.
  std::uint32_t width = 0;
  // On a page: where the line begins, down from the top of the page.
  std::uint32_t top = 0;
  std::uint16_t height = 0;
  // The space that belongs above it, whether or not the page has it there.
  std::uint16_t gap = 0;
  // How many places between words it has.
  std::uint16_t spaces = 0;
  std::uint8_t flags = 0;
  // On a line that stands beside its block's dropped capital: how many
  // such lines there are from this one down, itself among them, which on
  // the block's first line is all of them. 0 on any other line. The first
  // line's characters begin with the capital's, and its width is of the
  // rest. The last of them may be higher than the block's lines are, by
  // one line for each that the block lacks: its text is at the top.
  std::uint8_t beside = 0;
  // In a row of a table set side by side: where its block's lines begin in
  // its cell, from the side of the page lines are measured from, and how
  // wide they may be, in the measure's unit. A room of 0 is a line of no
  // such row, which is as wide as its block's lines may be.
  std::uint16_t left = 0;
  std::uint16_t room = 0;

  ChapterPlace Place() const noexcept { return {.block = block, .into = begin}; }
  bool Is(std::uint8_t flag) const noexcept { return (flags & flag) != 0; }
};

// A page.
struct ChapterPage {
  // There is such a page. There is none above a chapter's first line, and
  // none that begins at a chapter's end.
  bool found = false;
  // It was filled down from its first line; false, up from its last.
  bool filledDown = true;
  // The page holds fewer lines than fit on it. Either the pager ran out of
  // records or entries, or it dropped lines from the top of a page filled
  // up because the lines it read exceeded the page's height, which only a
  // damaged chapter causes.
  bool cutShort = false;
  // Its first line, and the line after its last.
  ChapterPlace first;
  ChapterPlace next;
  // How high its lines stand, from the top of the page to the bottom of
  // the last; and how many there are, in the records.
  std::uint32_t height = 0;
  std::uint32_t lines = 0;
};

// What a block's record comes to. Widths are in the measure's unit, and
// heights and spaces in the unit a page's height is given in.
struct BlockMeasures {
  // How wide the block's first line may be, and every line after it.
  std::uint16_t firstWidth = 0;
  std::uint16_t restWidth = 0;
  std::uint16_t lineHeight = 0;
  // The space above the block's first line, and below its last.
  std::uint16_t spaceBefore = 0;
  std::uint16_t spaceAfter = 0;
  // What ending a line inside a word costs (ParagraphSettings).
  std::uint32_t hyphenPenalty = 0;
  // Where the block's lines after its first begin, from the side of the
  // page lines are measured from, in the measure's unit; and, of the first
  // block of a row of a table, the gap between its columns and how narrow
  // a column may be before the row is set in order.
  std::uint16_t left = 0;
  std::uint16_t columnGap = 0;
  std::uint16_t narrowestColumn = 0;
  // How wide the page's text is, which the lines of a block with no
  // margins are: what a table's columns share.
  std::uint16_t pageWidth = 0;
  // Of the first block of a row of a table: how wide a character of the
  // text is, about, in the measure's unit, which the table's columns are
  // measured in (epub::SegmentColumn). 0 shares the columns evenly.
  std::uint16_t characterWidth = 0;
};

// What a block's dropped capital comes to.
struct DroppedMeasures {
  // How many of the block's first lines stand beside it; with none, it is
  // not dropped, and is set in the line. No more than
  // ChapterPager::kMostBeside are taken.
  std::uint8_t lines = 0;
  // How much narrower those lines are for it: the capital and the space
  // between it and them, in the measure's unit.
  std::uint16_t width = 0;
};

// How many lines a dropped capital stands beside, by its size, as a run's
// style has it in thousandths of its block's: none under 1.8 times, which
// is a first letter set larger and not dropped; two up to four times; and
// three over that. A book chose the size for its own face and the spacing
// of its own lines, which the reader's replace, so it is read as a count
// of lines and not as a size.
std::uint8_t DroppedLines(std::uint16_t size) noexcept;

// A book's spacing is written for screens wider and higher than a reader's
// page, and a setting holds it to what such a page can give, by the limits
// it is given. Every setting holds a book's spacing by the arithmetic
// below, each in whatever unit it gives widths and heights in.

// A limit that holds nothing.
inline constexpr std::uint16_t kNoSpacingLimit = 65535;

// How far a book's spacing is let go on a page. Each default is a choice,
// the reader's to change, and not a rule of the code: nothing assumes it.
struct SpacingLimits {
  // The furthest in a block's margin on either side may stand, however
  // many blocks it is inside, in thousandths of the page's text width;
  // kNoSpacingLimit for no limit. By default 15%.
  std::uint16_t mostMargin = 150;
  // The furthest the first line's indent may take it in from the margin,
  // or out from it, in thousandths of the page's text width;
  // kNoSpacingLimit for no limit. By default 10%.
  std::uint16_t mostIndent = 100;
  // The most space above a block, and the most below it, in thousandths of
  // the page's text height; kNoSpacingLimit for no limit. By default a
  // quarter.
  std::uint16_t mostSpace = 250;
  // The closest and the furthest apart a block's lines may be, where the
  // book says how far, in thousandths of the size the block's text is set
  // at; 0 and kNoSpacingLimit for none. By default the size itself, so
  // that lines do not overlap, and twice it.
  std::uint16_t leastLineHeight = 1000;
  std::uint16_t mostLineHeight = 2000;

  bool operator==(const SpacingLimits&) const noexcept = default;
};

// Limits that hold nothing: a book's spacing as it is written, but for
// what no page can show (HeldSides()).
inline constexpr SpacingLimits kNoSpacingLimits{.mostMargin = kNoSpacingLimit,
                                                .mostIndent = kNoSpacingLimit,
                                                .mostSpace = kNoSpacingLimit,
                                                .leastLineHeight = 0,
                                                .mostLineHeight = kNoSpacingLimit};

// How far in from each side of the page's text a block's lines stand.
struct BlockSides {
  // Every line after the first, at the left and at the right.
  std::int64_t left = 0;
  std::int64_t right = 0;
  // The first line.
  std::int64_t firstLeft = 0;
  std::int64_t firstRight = 0;
};

// Whether the book centers a block: its element has a width and `auto` for
// both side margins, which the importer records as kBreakCentred and the
// width.
bool IsCentered(const epub::BlockStyle& said) noexcept;

// A block's margins to the left and to the right.
struct SideMargins {
  std::int64_t left = 0;
  std::int64_t right = 0;
};

// The margins of a block that the book centers, given the margins of the
// blocks it is inside (`left` and `right`) and its own `width`, on a page
// whose text is `pageWidth` wide, all in one unit. The room that the
// margins and the width leave goes half to each side, and the odd unit to
// the right. A block at least as wide as that room keeps the margins it
// has. HeldSides() then holds the margins as it holds any, so the spacing
// limits also decide how narrow a centered block can get.
SideMargins CenteredMargins(std::int64_t left, std::int64_t right, std::int64_t width, std::int64_t pageWidth) noexcept;

// Where a block's lines stand, of its margins to the left and to the right
// and its first line's indent as the book gives them, on a page whose text
// is `pageWidth` wide, all in one unit. Each margin is held to between
// nothing and the limit's share of the page, whatever the margins of the
// blocks it is inside come to, since a record's margins are theirs added
// up. The indent is held by itself to its limit's share either way, and
// taken from the margin as held on the side lines start from, the left or,
// `fromRight`, the right; an indent that hangs out goes back as far as the
// edge of the page's text at the most. Whatever the limits, no line is
// narrower than a tenth of the page's text: the margin at the left, and the
// first line's side lines start from, are kept as far as that allows.
BlockSides HeldSides(std::int64_t left, std::int64_t right, std::int64_t indent, bool fromRight, std::int64_t pageWidth,
                     const SpacingLimits& limits) noexcept;

// The space above a block, or below it, that the book would have `space`,
// on a page whose text is `pageHeight` high: between nothing and the
// limit's share of the page, and 65535 at the most.
std::int64_t HeldSpace(std::int64_t space, std::int64_t pageHeight, const SpacingLimits& limits) noexcept;

// Whether a block's record says how far apart its lines are. A record that
// says they are nothing apart, as a multiple and as a length, says
// `line-height: normal`, as the importer writes it, which is as far apart
// as the face has its lines: that is no height of the book's.
bool SaysLineHeight(const epub::BlockStyle& said) noexcept;

// How far apart a block's lines are that the book would have `said` apart,
// held to the limits: `ofSize(thousandths)` is so many thousandths of the
// size the block's text is set at, in the unit `said` is in, worked out as
// the setting works out a book's multiple of it. Where the least is further
// apart than the most, the least.
template <typename OfSize>
constexpr std::int64_t HeldLineHeight(std::int64_t said, const SpacingLimits& limits, OfSize ofSize) noexcept {
  std::int64_t held = said;
  if (limits.mostLineHeight != kNoSpacingLimit) {
    const std::int64_t most = ofSize(limits.mostLineHeight);
    held = held < most ? held : most;
  }
  const std::int64_t least = ofSize(limits.leastLineHeight);
  return held > least ? held : least;
}

// What a run's style comes to: the measure's number for it, and what
// breaks its words, or null.
struct RunMeasures {
  std::uint16_t style = 0;
  Hyphenator* hyphenator = nullptr;
};

// What the pager asks of whoever knows how a book is to look.
//
// A block's record is asked of before any of the block's runs is, and no
// other block's is asked of until the block has been set. The record of the
// block before may be asked of first, for the space after it, and none of
// that block's runs then is; and so may the record of the first block of a
// cell of a table, for how wide its columns are. Of a block whose record
// says it begins with a dropped capital, the capital is asked of once its characters are known:
// after the run that says nothing and a style item that comes before the
// capital, and before any run that comes after it.
class BlockSetting {
 public:
  // What the block whose head this is comes to.
  virtual void MeasureBlock(const epub::SegmentBlock& block, BlockMeasures& measures) noexcept = 0;
  // What a run of the block's text comes to. Asked where a block's text
  // begins, of a style that says nothing, and at every style item.
  virtual void MeasureRun(const epub::SegmentBlock& block, const epub::RunStyle& run,
                          RunMeasures& measures) noexcept = 0;
  // What a block's dropped capital comes to: `capital` is its characters,
  // and `run` the style item they stand under, or one that says nothing.
  virtual void MeasureDropped(const epub::SegmentBlock& block, const epub::RunStyle& run, std::string_view capital,
                              DroppedMeasures& measures) noexcept = 0;
  // How high the lines of a block that is a picture are: `width` and
  // `height` are the picture's size as the document declares it, and
  // `picture` what the chapter says of the file, or null if it says
  // nothing.
  virtual std::uint16_t PictureHeight(const epub::SegmentBlock& block, const epub::StyleLength& width,
                                      const epub::StyleLength& height,
                                      const epub::SegmentPicture* picture) noexcept = 0;

 protected:
  ~BlockSetting() = default;  // Never destroyed through the interface.
};

// What is told of a block's lines (ChapterPager::BeginLines()).
class ChapterLineSink {
 public:
  // Called for each line, in order. It must not call the pager.
  virtual void OnChapterLine(const ChapterLine& line) noexcept = 0;

 protected:
  ~ChapterLineSink() = default;  // Never destroyed through the interface.
};

// The characters of a capital that a block's record says is dropped, taken
// from the front of the block's text as its items come, by the pager's
// rule (above): as many characters as the record says, a character being a
// byte and the bytes after it that go on with it, three more at the most;
// under the style item that comes before the first of them; and ended early
// by a style item after the first, a picture or the block's end. The pager
// gathers a block's capital with one of these, and so can whoever reads the
// block again to draw it, to find the same capital.
class CapitalGatherer {
 public:
  // The most bytes a capital has: three characters of four.
  static constexpr std::size_t kMostBytes = 12;

  // A block whose head is `head` is begun: gathering, if its record says
  // it begins with a capital that is dropped.
  void Begin(const epub::SegmentBlock& head) noexcept;
  // Its characters are still being read.
  bool Gathering() const noexcept { return gathering_; }
  // Something of it has been read.
  bool Started() const noexcept { return size_ != 0; }
  // Takes characters of it from the front of `text`, which is left with
  // what comes after them.
  void Take(std::string_view& text) noexcept;
  // A style item before its first character: the style it stands under.
  void Under(const epub::RunStyle& run) noexcept { run_ = run; }
  // It is over, as much of it as there is.
  void End() noexcept { gathering_ = false; }

  // Its characters, and the style item it stands under.
  std::string_view Capital() const noexcept { return {bytes_.data(), size_}; }
  const epub::RunStyle& Run() const noexcept { return run_; }

 private:
  bool gathering_ = false;
  std::uint8_t wanted_ = 0;  // So many more characters,
  std::uint8_t goesOn_ = 0;  // and so many bytes the one under way may still have.
  std::uint8_t size_ = 0;
  std::array<char, kMostBytes> bytes_{};
  epub::RunStyle run_;
};

class ChapterPager final : private TextLineSink {
 public:
  // The byte that stands for a picture among a block's characters.
  static constexpr char kPictureByte = 0x1A;
  // The fewest records for lines it will work with.
  static constexpr std::size_t kMinLines = 8;
  // How many blocks it remembers what the block after needs of.
  static constexpr std::size_t kBlocksRemembered = 4;
  // How many blocks it keeps the places of.
  static constexpr std::size_t kPlacesKept = 64;
  // How many rows of tables it remembers the extent and the setting of,
  // and how many tables' first rows how many columns they reach.
  static constexpr std::size_t kRowsRemembered = 4;
  static constexpr std::size_t kFirstRowsRemembered = 4;
  // How many tables it remembers what their columns come to of.
  static constexpr std::size_t kTablesRemembered = 4;
  // The most lines that stand beside a dropped capital, and the most bytes
  // a capital has: three characters of four.
  static constexpr std::size_t kMostBeside = LineBreaker::kMaxFirstLines;
  static constexpr std::size_t kMostCapitalBytes = CapitalGatherer::kMostBytes;
  // The most characters a page sets that it does not show, of the blocks
  // its lines are in: a block is set from its start and as far as a page
  // needs, and has epub::kSegmentMostBlockCharacters at the most, which
  // the reader holds a segment to. Filling a page down, that is what is
  // above its first line in that line's block, and what is set below its
  // last, in that line's block or, where the last line ends its block, in
  // the block after: two blocks' worth, however long the paragraph is.
  // Filling one up, or about a place, the page is found first and then
  // filled down, which sets its own lines twice and twice that besides.
  // Lines kept together that go over to the next page together are set
  // besides, as a row of a table is that is set in order once it has been
  // set side by side.
  static constexpr std::uint64_t kMostUnshownDown = 2ULL * epub::kSegmentMostBlockCharacters;
  static constexpr std::uint64_t kMostUnshown = 2 * kMostUnshownDown;

  // What a step did.
  struct StepWork {
    std::uint8_t readerCalls = 0;  // Calls of the reader that read.
    std::uint8_t setterCalls = 0;  // Calls of the setter that set.
    std::uint32_t lines = 0;       // Lines taken in.
  };

  // `reader` has a chapter open while any work is asked for. `setter` is
  // what blocks are set with, with the memory it was given, and `measure`
  // what it measures text with; `setting` says what a block comes to.
  // `entries` are for the chooser that fills a page up, and `lines` the
  // records a page's lines are given in. All of them are the caller's,
  // alive for as long as this is in use, and the setter and the records
  // left alone while a piece of work is under way.
  ChapterPager(epub::SegmentReader& reader, ParagraphSetter& setter, TextMeasure& measure, BlockSetting& setting,
               std::span<PageFromBottom::Entry> entries, std::span<ChapterLine> lines) noexcept;

  ChapterPager(const ChapterPager&) = delete;
  ChapterPager& operator=(const ChapterPager&) = delete;
  ~ChapterPager() = default;

  // Each of these begins a piece of work; then Step(), and Page() or the
  // sink has what was asked for. `pageHeight` is how high a page is.

  // The page that begins with the line holding a place: the last line of
  // the block that begins at or before so many characters into it.
  [[nodiscard]] PagerStatus BeginDown(ChapterPlace first, std::uint16_t pageHeight) noexcept;
  // The page that ends with the last line that begins before a place: for
  // the place a line begins at, the line above it; for the chapter's end,
  // the chapter's last line.
  [[nodiscard]] PagerStatus BeginUp(ChapterPlace before, std::uint16_t pageHeight) noexcept;
  // The page a chapter entered at a place is shown: it begins with the
  // line holding the place, or a little above it where that line is kept
  // with those before (PageHolding).
  [[nodiscard]] PagerStatus BeginAbout(ChapterPlace place, std::uint16_t pageHeight) noexcept;
  // The lines of one block, each told to `sink` as it is known, which
  // must stay alive until the work is over. Their `top` says nothing. A
  // block of a row of a table is set as on pages `pageHeight` high.
  [[nodiscard]] PagerStatus BeginLines(std::uint32_t block, ChapterLineSink& sink, std::uint16_t pageHeight) noexcept;

  // Does the next piece of whatever was begun. Returns true if there is
  // more to do, false once it is over: Status() says how it ended.
  [[nodiscard]] bool Step() noexcept;
  PagerStatus Status() const noexcept { return status_; }
  // Gives up the piece of work under way, if there is one: it ends
  // kGivenUp, as one that failed between two steps ends, and another may be
  // begun. What is remembered of blocks stays.
  void GiveUp() noexcept;
  // How the reader failed, after kReadFailed, and the setter after
  // kSetFailed.
  epub::SegmentStatus ReaderStatus() const noexcept { return readerStatus_; }
  ParagraphStatus SetterStatus() const noexcept { return setterStatus_; }

  // The page that was asked for, once the work has ended kOk, and its
  // lines. They stand until the next piece of work is begun.
  const ChapterPage& Page() const noexcept { return page_; }
  std::span<const ChapterLine> Lines() const noexcept { return lines_.first(page_.lines); }

  // The chapter's end, as a place.
  ChapterPlace End() const noexcept { return {.block = reader_.Blocks(), .into = 0}; }

  // The reader has another chapter open, or the setting says other things
  // than it did: what was remembered of blocks is forgotten.
  void Forget() noexcept;

  // What the last step did.
  const StepWork& LastStep() const noexcept { return step_; }
  // What has been done since this was made: blocks given to the setter,
  // and the characters of them it was given, which are more than the
  // pages hold wherever a block was set from its start for a page further
  // down it, or set twice; heads read only for what a block gives the one
  // after it; blocks gone to by the index, and by a place that was kept;
  // blocks read through on the way to another; and blocks set with a
  // capital dropped beside their first lines.
  std::uint32_t BlocksSet() const noexcept { return blocksSet_; }
  std::uint64_t CharactersSet() const noexcept { return charactersSet_; }
  std::uint32_t HeadsRead() const noexcept { return headsRead_; }
  std::uint32_t BlocksFound() const noexcept { return blocksFound_; }
  std::uint32_t BlocksKnown() const noexcept { return blocksKnown_; }
  std::uint32_t BlocksPassed() const noexcept { return blocksPassed_; }
  std::uint32_t CapitalsDropped() const noexcept { return capitalsDropped_; }
  // Rows of tables set that were not remembered; and rows set side by side
  // and in order, each time one is set.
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
  // Where the reading and setting of the block in hand stands.
  enum class Feed : std::uint8_t {
    kIdle,
    kFinding,     // Going to a block: the index is being looked in,
    kPassHead,    // or a block before it is being read through.
    kPassItems,   //
    kBeforeHead,  // The head of the block before, for what it gives this one.
    kHead,        // This block's head.
    kItems,       // Its items, one after another.
    kCapital,     // A capital that is not dropped is going to the setter.
    kText,        // Text of it is going to the setter.
    kPictureSize,
    kPictureByte,
    kFinish,      // The setter is giving out the last lines.
    kRowHead,     // The head of a block of a row, for where it ends and how far its cells reach.
    kRowGive,     // Going up: a row's blocks after its first, each given to the chooser with no line.
    kHeadInHand,  // The head of the block after a row, read to find where the row ended, is taken.
    kColumns,     // What a table's columns come to, for the row whose first block's head is in hand.
  };
  // What a block gives the one after it.
  struct Remembered {
    bool known = false;
    bool keepWithNext = false;
    std::uint16_t spaceAfter = 0;
    std::uint32_t block = 0;
  };

  // A row of a table: its blocks, and how it is set.
  struct Row {
    bool known = false;
    bool sideBySide = false;  // Set side by side; false, in order.
    std::uint32_t first = 0;
    std::uint32_t last = 0;
    std::uint16_t columns = 0;
  };
  // Where a block is, as far as rows go: in no cell, in a cell of a table
  // in no cell, or in one deeper.
  enum class InTable : std::uint8_t { kNo, kOuter, kDeeper };

  // Where a block is in the chapter's segment, as its head or the index
  // says: 12 bytes. No chapter has a block of the number that says no
  // block is kept here.
  struct Kept {
    static constexpr std::uint32_t kNoBlock = 0xFFFFFFFFU;
    std::uint32_t block = kNoBlock;
    std::uint32_t offset = 0;
    std::uint32_t charactersBefore = 0;
  };

  void OnLine(const TextLine& line) noexcept override;

  PagerStatus Begin(Job job, std::uint16_t pageHeight) noexcept;
  PagerStatus Fail(PagerStatus status) noexcept;
  void FailRead(epub::SegmentStatus status) noexcept;
  void Done() noexcept;

  // Begins the reading and setting of a block; and forgets what was in hand
  // of the one before.
  void StartBlock(std::uint32_t block) noexcept;
  void ResetBlock(std::uint32_t block) noexcept;
  // Goes to a block, and then on to `then`.
  void GoTo(std::uint32_t block, Feed then) noexcept;
  void FeedStep() noexcept;
  void StepFinding() noexcept;
  void StepPassing() noexcept;
  void StepBeforeHead() noexcept;
  void StepHead() noexcept;
  // The head of the block in hand has been read: what it says is taken.
  void TakeHead() noexcept;
  void StepItems() noexcept;
  void GiveSetter(std::string_view& text, std::uint16_t style) noexcept;
  // Begins the setting of the block in hand, its lines as wide as the
  // record and the capital leave them. False if the setter would not.
  bool BeginSetter() noexcept;
  // The capital is known, as much of it as there is: the setting is asked
  // what it comes to, and the block's setting begun. False if that failed.
  bool SettleCapital() noexcept;
  void Remember(std::uint32_t block, bool keepWithNext, std::uint16_t spaceAfter) noexcept;
  const Remembered* Recall(std::uint32_t block) const noexcept;
  // Where a block is: kept, and looked for among those kept.
  void Keep(std::uint32_t block, std::uint32_t offset, std::uint32_t charactersBefore) noexcept;
  const Kept* PlaceOf(std::uint32_t block) const noexcept;

  // A line of the block in hand; and the block is over, read to its end or
  // left where a line said to stop.
  void TakeLine(const ChapterLine& line) noexcept;
  void BlockOver(bool whole) noexcept;

  // Rows of tables.
  static InTable PlaceInTable(const epub::SegmentBlock& head) noexcept;
  // Where the row and the table of the block whose head this is begin;
  // false for a block in no cell, or one that does not say, or says what
  // cannot be.
  static bool StartsOf(const epub::SegmentBlock& head, std::uint32_t block, std::uint32_t& row,
                       std::uint32_t& table) noexcept;
  // The block whose head this is, is of the row being set side by side.
  bool InRowInHand(const epub::SegmentBlock& head, std::uint32_t block) const noexcept;
  // A row remembered, by its first block.
  const Row* RowAt(std::uint32_t first) const noexcept;
  // How many columns the first row of the table that begins with a block
  // reaches, if that is remembered; 0 if not.
  std::uint16_t FirstRowColumns(std::uint32_t table) const noexcept;
  void RememberRow(const Row& row) noexcept;
  // What the columns of the table that begins with a block come to, if that
  // is remembered; and the step that reads it for the row in hand.
  struct TableColumns;
  const TableColumns* ColumnsOf(std::uint32_t table) const noexcept;
  void StepColumns() noexcept;
  // Shares the page's text among the row's columns: false if they would be
  // too narrow.
  bool ShareColumns() noexcept;
  // The head of the block in hand has been read: false if it is set as
  // any other block is, true if the work goes another way (setting its row
  // from its first block).
  bool EnterRow() noexcept;
  // Sets a row side by side, from its first block, in so many columns; with
  // none said, the row's heads are read for how far its cells reach first.
  // `inHand` where the first block's head is in hand, and is set from.
  void StartRow(std::uint32_t first, std::uint16_t columns, bool inHand) noexcept;
  // The head of a block has been read while a row is set side by side:
  // false if it is set as a cell of the row, true if the row ended before
  // it or is to be set in order.
  bool RowHead() noexcept;
  // The heads of the table's first row are read on, to where it ends, for
  // how far its cells reach; and then it is set.
  void PassRowBlock() noexcept;
  void StepRowHead() noexcept;
  void RowScanned() noexcept;
  void RowInOrder() noexcept;
  // The block in hand is of the row being set side by side: how wide its
  // lines are, and where. False if the row's columns would be too narrow,
  // which its first block says.
  bool MeasureCell() noexcept;
  void RowLine(ChapterLine line) noexcept;
  // A block of the row being set side by side is over; and the row is.
  void RowBlockOver() noexcept;
  void RowOver() noexcept;
  // The work goes on with the block after the row.
  void GoOnAfterRow() noexcept;
  // Filling a page up: the lines at its top give way, a line as pages are
  // chosen at a time, until `wanted` more records are free.
  void MakeRoom(std::uint32_t wanted) noexcept;
  // Drops lines from the top of the page being filled up until the
  // remaining lines fit the page's height, or one line remains.
  void FitUp() noexcept;
  // Removes the first `records` records of the page being filled up, and
  // recomputes the top of each remaining line from the new first line.
  void DropTop(std::uint32_t records) noexcept;
  // Going up: the row's blocks after its first are given with no line, one
  // a step, and then its first, with the row's line.
  void StepRowGive() noexcept;
  void GiveRow() noexcept;
  // The line a row set side by side is, as pages are chosen.
  ChapterLine RowAsLine() const noexcept;
  // How many records the first `lines` lines of a page are, as pages are
  // chosen.
  std::uint32_t RecordsOf(std::uint32_t lines) const noexcept;

  static PageLine PageLineOf(const ChapterLine& line, std::uint32_t tag) noexcept;
  void BeginFillingDown(ChapterPlace first) noexcept;
  void Offer(const ChapterLine& line) noexcept;
  void FinishDown() noexcept;
  void NextUpBlock() noexcept;
  void FinishUpFind() noexcept;
  void FinishUpFill() noexcept;
  void FinishAboutFind() noexcept;

  epub::SegmentReader& reader_;
  ParagraphSetter& setter_;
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
  std::uint32_t blocksFound_ = 0;
  std::uint32_t blocksKnown_ = 0;
  std::uint32_t blocksPassed_ = 0;
  std::uint32_t capitalsDropped_ = 0;
  std::uint32_t rowsFound_ = 0;
  std::uint32_t rowsSideBySide_ = 0;
  std::uint32_t rowsInOrder_ = 0;

  // Reading: which block the reader will read next, if that is known; and
  // the block being gone to.
  bool placed_ = false;
  std::uint32_t nextBlock_ = 0;
  std::uint32_t goingTo_ = 0;
  std::uint32_t passing_ = 0;
  Feed then_ = Feed::kIdle;
  std::array<Remembered, kBlocksRemembered> remembered_{};
  std::size_t rememberNext_ = 0;
  std::array<Kept, kPlacesKept> kept_{};
  std::size_t keepNext_ = 0;

  // The block in hand.
  Feed feed_ = Feed::kIdle;
  std::uint32_t block_ = 0;
  epub::SegmentBlock head_;
  BlockMeasures measures_;
  std::array<std::uint16_t, kMostBeside> firstWidths_{};
  bool keptWithBefore_ = false;
  std::uint16_t spaceAbove_ = 0;
  std::uint16_t lineHeight_ = 0;
  std::uint16_t style_ = 0;
  std::string_view text_;       // What is left of the text item in hand: it lies in the reader's page.
  std::string_view picture_;    // What is left of the byte that stands for a picture.
  bool somethingSeen_ = false;  // Text or a picture has come in the block.
  std::uint16_t pictureNumber_ = 0;
  epub::StyleLength pictureWidth_;
  epub::StyleLength pictureHeight_;
  std::uint32_t blockLines_ = 0;
  bool stop_ = false;  // A line said that no more of the block is wanted.

  // The capital the block in hand begins with, if its record says it has
  // one.
  CapitalGatherer capital_;          // Its characters and the style item they stand under,
  std::uint16_t capitalStyle_ = 0;   // and the measure's number for that.
  std::string_view capitalText_;     // Not dropped: what is left of it to give the setter,
  Feed afterCapital_ = Feed::kIdle;  // and what comes after that.
  std::uint8_t beside_ = 0;          // Dropped: how many lines stand beside it,
  std::uint16_t droppedWidth_ = 0;   // how much narrower they are,
  std::uint32_t droppedBytes_ = 0;   // and how many bytes the setter was not given.
  // The latest line that may be the block's last, kept back until that is
  // known: a line beside the capital, or one the setter says ends where
  // the text asked or with the block.
  bool hasHeld_ = false;
  ChapterLine held_;
  // Its end says the block after carries it on.
  bool carriedOn_ = false;

  // Rows of tables remembered.
  std::array<Row, kRowsRemembered> rows_{};
  std::size_t rowNext_ = 0;
  // Tables' first rows, by the table's first block: how many columns their
  // cells reach, that the first row's heads were read for.
  struct FirstRow {
    std::uint32_t first = Kept::kNoBlock;
    std::uint16_t columns = 0;
  };
  std::array<FirstRow, kFirstRowsRemembered> firstRows_{};
  std::size_t firstRowNext_ = 0;
  // Tables, by their first block: what their columns come to, as the
  // chapter's columns page says; none, where it has none.
  struct TableColumns {
    std::uint32_t first = Kept::kNoBlock;
    std::uint8_t count = 0;
    std::array<epub::SegmentColumn, epub::kSegmentTableColumns> columns{};
  };
  std::array<TableColumns, kTablesRemembered> tables_{};
  std::size_t tableNext_ = 0;
  std::uint32_t rowTable_ = 0;  // The first block of the table of the row in hand.
  // The row set side by side that the block in hand is of.
  bool inRow_ = false;
  Row row_;
  bool rowScanning_ = false;        // Its heads are being read for how far its cells reach,
  std::uint32_t rowAt_ = 0;         // the block whose head is being read.
  bool headAfterRow_ = false;       // The head in hand is of the block after it.
  std::uint32_t rowFrom_ = 0;       // The block whose head came to it, what it was begun from,
  bool hasFromPlace_ = false;       //
  Kept fromPlace_;                  //
  bool hasFromBefore_ = false;      // and what the block before it gave it.
  Remembered fromBefore_;           //
  std::uint16_t rowLeft_ = 0;       // Where its columns begin, how wide all of them are with the
  std::uint16_t rowWidth_ = 0;      // gaps between them, in the measure's unit,
  std::uint16_t rowColumnGap_ = 0;  // the gap,
  std::uint16_t rowColumn_ = 0;     // how wide one column is, where they are even;
  bool rowShared_ = false;          // where they are not, where each begins, and the last ends,
  std::array<std::uint32_t, epub::kSegmentTableColumns + 1> rowEdges_{};  // with a gap after it;
  bool rowFromRight_ = false;                                             // and whether they go from the right.
  std::uint32_t rowRecord_ = 0;   // The record its first line is in, and how many lines it has.
  std::uint32_t rowLines_ = 0;    //
  std::uint32_t rowHeight_ = 0;   // How high its highest cell is so far,
  std::uint16_t rowGap_ = 0;      // the space above it,
  std::uint8_t rowFlags_ = 0;     // and what is kept of its first line.
  std::uint16_t cellColumn_ = 0;  // The cell in hand: its column,
  bool cellFirst_ = false;        // whether the block in hand is its first,
  std::uint32_t cellHeight_ = 0;  // and how high its lines stand so far.
  std::uint16_t cellLeft_ = 0;    // Where the block in hand's lines are, and how wide.
  std::uint16_t cellRoom_ = 0;    //
  bool rowSeeking_ = false;       // The work was seeking a place when it came to the row,
  bool rowGivenFirst_ = false;    // or, going up, the row is the first block given;
  std::uint32_t toGive_ = 0;      // and so many of its blocks are still to be given with no line.

  // The page being made.
  ChapterPage page_;
  std::uint16_t pageHeight_ = 0;
  ChapterPlace asked_;            // The place the work was begun with.
  std::uint32_t count_ = 0;       // Records in use.
  bool seeking_ = false;          // The line holding a place is still being looked for:
  bool hasPending_ = false;       // the last line that began at or before it,
  ChapterLine pending_;           // so far.
  bool over_ = false;             // Filling down: a line was refused,
  bool hasRefused_ = false;       // which was this one,
  ChapterPlace refused_;          //
  bool forced_ = false;           // for want of a record.
  std::uint32_t firstGiven_ = 0;  // Going up: the first block given to the chooser,
  std::uint32_t limit_ = 0;       // and how much of the block in hand is given.
  bool given_ = false;
  ChapterPlace fillFirst_;    // Filling a page found by going up: its first line,
  std::uint32_t toPass_ = 0;  // how many lines there are no records for,
  std::uint32_t y_ = 0;       // and how high the lines so far stand;
  bool pastAsked_ = false;    // and its last line a row that holds the place asked for,
  ChapterPlace afterRow_;     // which the page ends before the place after.
};

}  // namespace bn::layout
