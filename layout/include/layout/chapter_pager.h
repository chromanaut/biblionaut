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
// to query, and the TextMeasure that the setter measures text with.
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
//     kPictureByte, in the style of the text around it. The setter puts
//     nothing but text in a line, and this byte stands for the picture until
//     the setter can place one.
//   - In a block that is a picture (SegmentBlockKind::kPicture), if the
//     picture comes before any text, the lines are as high as the setting
//     returns for the picture.
//   - A block that produces no line (a rule, or a block of nothing but
//     spaces) becomes one empty line.
//   - No page ends after a block's first line, and no page begins with its
//     last line: the pager keeps the second line with the first, and the
//     last line with the one before it. So no paragraph is left with one
//     line at the foot of a page, or with one line at the top of the next
//     (two lines at each end, which is what CSS sets for `orphans` and
//     `widows` unless a book sets them), and a block of three lines or
//     fewer is on one page. The pager knows which line is the block's last
//     only when the block ends. The setter marks that line, as it marks a
//     line that ends at a forced break (TextLine::last), and the pager holds
//     back a line with that mark until the next line arrives or the block
//     ends.
//   - The importer stores a paragraph longer than a block may be in blocks
//     that each continue the one before (epub::kBreakCarriesOn), and the
//     pager lays it out as one paragraph as far as it can while working one
//     block at a time. A block whose end records that the next block continues
//     it (SegmentItem::carriedOn) ends no paragraph: the setter chooses and
//     lays out its last line as any other line (ParagraphSetter::Finish())
//     and does not mark it last, and the pager does not keep it with the
//     line before. The first line of a block that continues another has no
//     space above it, whatever either block's record sets, and is kept with
//     the line before only where its own block keeps its lines together,
//     whatever the block before sets. The block's second line is not kept
//     with its first.
//     The block's last line, where the paragraph ends, is kept with the line
//     before even where that line is in the block before.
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
//     the capital early. Where the setting reports that the capital stands
//     beside no line, or is as wide as the block's lines after the first, the
//     setter lays it out in the line with the rest, as the block's text has it.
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
//     the page's text width (BlockMeasures::pageWidth) evenly, less a gap
//     between each two (BlockMeasures::columnGap), and the pager places a
//     cell further over in the last column. The pager lays out each block in
//     its cell's columns, with the block's own margins (including its cell's
//     padding) inside them unless they leave no room, and the blocks of a
//     cell stand one below another in it. To a page, a row is one line, as
//     high as its highest cell, with the space above it and the keep and
//     page-start flags of its first block's first line. A page breaks
//     between rows, and a page's records hold every line of every cell of
//     the rows on it. Each record holds where its block's lines are in its
//     cell (ChapterLine::left, room), and the pager marks each record except
//     the row's first kLineSameRow. The pager drops no capital in a row laid
//     out side by side.
//
//     The pager lays out a row in order, one block below another as with any
//     other blocks, where its columns would be narrower than the setting's
//     narrowestColumn, where a table is inside one of its cells, where the
//     row is higher than the page, or where it has more lines than there are
//     records for a page. It also lays out in order a block in a cell that
//     does not record where its row begins. Only the row itself, together with
//     what its blocks record about their table's first row, decides which way
//     the pager lays it out, so that every way of reaching a page agrees. If
//     the pager has begun a row side by side and must lay it out in order
//     after all, it starts again from the block that led it to the row, and
//     goes to that block the same way as before.
//
// The pager returns a page as its lines, in records that the caller
// provides, and not as their text: the code that draws the page reads the
// text again. A page has no more lines than there are records. A page
// filled down ends where the records run out, as it would where the page
// was full. A page filled up begins with the first line that there is a
// record for. Both report this (ChapterPage::cutShort).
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

// A place in a chapter: a block, and a count of characters into it. A
// line's place is where it begins. The block after a chapter's last block,
// with no characters, is the chapter's end.
struct ChapterPlace {
  std::uint32_t block = 0;
  std::uint32_t into = 0;

  bool operator==(const ChapterPlace&) const noexcept = default;
};

// The flags of a line (ChapterLine::flags).
inline constexpr std::uint8_t kLineKept = 1U << 0U;      // It is kept with the line before it.
inline constexpr std::uint8_t kLineStarts = 1U << 1U;    // It starts a page, whatever is above it.
inline constexpr std::uint8_t kLineHyphen = 1U << 2U;    // A hyphen is shown at its end.
inline constexpr std::uint8_t kLineLast = 1U << 3U;      // It ends its paragraph, or at a forced break.
inline constexpr std::uint8_t kLineOverfull = 1U << 4U;  // It is wider than its block's lines may be.
inline constexpr std::uint8_t kLineFirst = 1U << 5U;     // It is its block's first line.
// It is in the same row of a table as the line before it, and the page
// chooser counts the two as one line. Its `top` is still its own.
inline constexpr std::uint8_t kLineSameRow = 1U << 6U;

// One line of a chapter. 32 bytes.
struct ChapterLine {
  std::uint32_t block = 0;
  // The characters of the block that are on it: from `begin` up to, and
  // not including, `end`, as TextLine has them.
  std::uint32_t begin = 0;
  std::uint32_t end = 0;
  // How wide they are, in the measure's unit.
  std::uint32_t width = 0;
  // On a page: where the line begins, down from the top of the page.
  std::uint32_t top = 0;
  std::uint16_t height = 0;
  // The space that belongs above it, whether or not the page has it there.
  std::uint16_t gap = 0;
  // How many spaces between words it has.
  std::uint16_t spaces = 0;
  std::uint8_t flags = 0;
  // On a line that stands beside its block's drop cap: how many such lines
  // there are from this one down, including this one, which on the block's
  // first line is all of them. 0 on any other line. The first line's
  // characters begin with the capital's, and its width covers only the
  // text after the capital. The setter leaves out any spaces between the
  // capital and the next word (ParagraphSetter::IsSpace), so the width does
  // not count them, and code that draws the line skips them. The last of
  // these lines may be higher than the others, by one line for each line
  // that the block lacks, with its text at the top.
  std::uint8_t beside = 0;
  // In a row of a table laid out side by side: where its block's lines begin
  // in its cell, measured from the side of the page that lines are measured
  // from, and how wide they may be, in the measure's unit. A room of 0 marks
  // a line in no such row, which is as wide as its block's lines may be.
  std::uint16_t left = 0;
  std::uint16_t room = 0;

  ChapterPlace Place() const noexcept { return {.block = block, .into = begin}; }
  bool Is(std::uint8_t flag) const noexcept { return (flags & flag) != 0; }
};

// A page.
struct ChapterPage {
  // The page exists. There is no page above a chapter's first line, and
  // none that begins at a chapter's end.
  bool found = false;
  // True if it was filled down from its first line; false if it was filled
  // up from its last.
  bool filledDown = true;
  // It holds fewer lines than it could. Either the records or entries ran
  // out, or the pager dropped lines from the top of a page filled up because
  // the lines it read exceeded the page's height, which only a damaged
  // chapter causes.
  bool cutShort = false;
  // Its first line, and the line after its last.
  ChapterPlace first;
  ChapterPlace next;
  // How far down its lines reach, from the top of the page to the bottom of
  // the last line; and how many lines there are in the records.
  std::uint32_t height = 0;
  std::uint32_t lines = 0;
};

// What a block's record means on a page. Widths are in the measure's unit,
// and heights and spaces are in the unit of the page's height.
struct BlockMeasures {
  // How wide the block's first line may be, and every line after it.
  std::uint16_t firstWidth = 0;
  std::uint16_t restWidth = 0;
  std::uint16_t lineHeight = 0;
  // The space above the block's first line, and below its last.
  std::uint16_t spaceBefore = 0;
  std::uint16_t spaceAfter = 0;
  // What ending a line inside a word costs, and what lines that end with
  // hyphens cost besides (ParagraphSettings).
  std::uint32_t hyphenPenalty = 0;
  HyphenCosts hyphenCosts;
  // Where the block's lines after its first begin, measured from the side
  // of the page that lines are measured from, in the measure's unit; and,
  // for the first block of a row of a table, the gap between the row's
  // columns and how narrow a column may be before the pager lays out the
  // row in order.
  std::uint16_t left = 0;
  std::uint16_t columnGap = 0;
  std::uint16_t narrowestColumn = 0;
  // The width of the page's text, which is the width of the lines of a
  // block with no margins. A table's columns share this width.
  std::uint16_t pageWidth = 0;
  // For the first block of a row of a table: the approximate width of a
  // character of the text, in the measure's unit. The table's columns are
  // measured in characters (epub::SegmentColumn). 0 shares them evenly.
  std::uint16_t characterWidth = 0;
};

// What a block's drop cap needs on a page.
struct DroppedMeasures {
  // How many of the block's first lines stand beside it. With none, the
  // pager does not drop it, and the setter lays it out in the line. The
  // pager uses no more than ChapterPager::kMostBeside.
  std::uint8_t lines = 0;
  // How much narrower the capital makes those lines: the capital and the
  // space between it and them, in the measure's unit.
  std::uint16_t width = 0;
};

// How many lines a drop cap stands beside, by its size, which a run's style
// states in thousandths of its block's size: none under 1.8 times, which is a
// first letter set larger and not dropped; two up to four times; and three
// above that. A book chose the size for its own face and its own line
// spacing, which the reader's face and spacing replace, so this function
// reads the size as a count of lines and not as a size.
std::uint8_t DroppedLines(std::uint16_t size) noexcept;

// The size of a book's text in CSS pixels where the book declares none, which
// is the text that a book's pictures are made to stand beside.
inline constexpr std::uint32_t kBookTextPixels = 16;

// How large a book shows a picture, in CSS pixels.
struct BookPicture {
  std::uint32_t width = 0;
  std::uint32_t height = 0;
};

// The size at which a book shows a picture. `width` and `height` are the
// picture's size as the document declares it, and `picture` is what the chapter
// records about the file, or null. The picture is as large as the document
// declares it, with the side that the document does not declare in proportion
// to the picture's own size. Where the document declares both, the picture
// keeps its shape and fits within both, and where it declares neither, the
// picture is as large as its own pixels. An em counts as kBookTextPixels, and
// a percentage counts for nothing. Both sides are 0 for a picture whose own
// size the chapter does not record.
BookPicture BookPictureSize(const epub::StyleLength& width, const epub::StyleLength& height,
                            const epub::SegmentPicture* picture) noexcept;

// The widest picture that is a drop cap, in CSS pixels: ten times a book's
// text size. A wider picture at the start of a paragraph is an illustration
// that the book lays text out beside.
inline constexpr std::uint32_t kWidestDroppedPicture = 10 * kBookTextPixels;

// How many lines a drop cap that is a picture stands beside, by the size at
// which the book shows it (BookPictureSize()). It is as many as DroppedLines()
// returns for a letter as large as the picture is high, in a text of
// kBookTextPixels: none under 1.8 times, which is a small picture in its line;
// two up to four times; and three above that. It is none for a picture wider
// than kWidestDroppedPicture, or of no size.
std::uint8_t DroppedPictureLines(const BookPicture& shown) noexcept;

// A book's spacing is written for screens wider and higher than a reader's
// page. A setting limits it to what such a page can accommodate, by the
// limits that it receives. Every setting applies the arithmetic below to a
// book's spacing, each in whatever unit it uses for widths and heights.

// A limit that limits nothing.
inline constexpr std::uint16_t kNoSpacingLimit = 65535;

// The limits on a book's spacing on a page. Each default is a choice that
// the reader can change, and not a rule of the code: no code assumes it.
struct SpacingLimits {
  // The furthest in that a block's margin on either side may reach, however
  // many blocks the block is inside, in thousandths of the page's text
  // width; kNoSpacingLimit for no limit. By default 15%.
  std::uint16_t mostMargin = 150;
  // The furthest that the first line's indent may move it in from the
  // margin, or out from it, in thousandths of the page's text width;
  // kNoSpacingLimit for no limit. By default 10%.
  std::uint16_t mostIndent = 100;
  // The most space above a block, and the most below it, in thousandths of
  // the page's text height; kNoSpacingLimit for no limit. By default a
  // quarter.
  std::uint16_t mostSpace = 250;
  // The closest and the furthest apart a block's lines may be, where the
  // book specifies how far, in thousandths of the size at which the block's
  // text is laid out; 0 and kNoSpacingLimit for no limit. By default the size
  // itself, so that lines do not overlap, and twice the size.
  std::uint16_t leastLineHeight = 1000;
  std::uint16_t mostLineHeight = 2000;

  bool operator==(const SpacingLimits&) const noexcept = default;
};

// Limits that limit nothing: they keep a book's spacing as it is written,
// except for what no page can show (HeldSides()).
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
// whose text is `pageWidth` wide, all in one unit. Each side receives half
// of the room that the margins and the width leave, and the right side also
// receives the odd unit. A block at least as wide as that room keeps its
// margins. HeldSides() then limits these margins as it limits any others,
// so the spacing limits also decide how narrow a centered block can get.
SideMargins CenteredMargins(std::int64_t left, std::int64_t right, std::int64_t width, std::int64_t pageWidth) noexcept;

// Where a block's lines stand, given its left and right margins and its
// first line's indent as the book sets them, on a page whose text is
// `pageWidth` wide, all in one unit. Each margin is limited to between zero
// and the limit's share of the page, whatever the margins of the blocks it
// is inside add up to, since a record's margins are the sum of theirs. The
// indent is limited separately to its limit's share in either direction,
// and measured from the limited margin on the side that lines start from:
// the left, or the right with `fromRight`. A hanging indent reaches back at
// most to the edge of the page's text. Whatever the limits, no line is
// narrower than a tenth of the page's text: the function keeps the left
// margin, and the first line's margin on the side that lines start from, as
// far as that allows.
BlockSides HeldSides(std::int64_t left, std::int64_t right, std::int64_t indent, bool fromRight, std::int64_t pageWidth,
                     const SpacingLimits& limits) noexcept;

// The space above or below a block, where the book specifies `space`, on a
// page whose text is `pageHeight` high: between zero and the limit's share
// of the page, and 65535 at the most.
std::int64_t HeldSpace(std::int64_t space, std::int64_t pageHeight, const SpacingLimits& limits) noexcept;

// Whether a block's record specifies how far apart its lines are. A zero
// multiple and a zero length in a record mean `line-height: normal`, which
// is how the importer writes it: lines as far apart as the face spaces
// them. That is not a height that the book specifies.
bool SaysLineHeight(const epub::BlockStyle& said) noexcept;

// How far apart a block's lines are, where the book specifies `said`,
// within the limits. `ofSize(thousandths)` returns that many thousandths of
// the size at which the block's text is laid out, in the unit of `said`,
// computed as the setting computes a book's multiple of the size. Where the
// least is further apart than the most, the result is the least.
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

// What a run's style means: the measure's number for it, and the
// hyphenator that breaks its words, or null.
struct RunMeasures {
  std::uint16_t style = 0;
  Hyphenator* hyphenator = nullptr;
};

// What the pager requests from the code that knows how a book should look.
//
// The pager requests the measures of a block's record before those of any of
// the block's runs, and requests no other block's record until it has laid
// out the block. It may first request the record of the block before, for
// the space after that block, and then requests none of that block's runs.
// It may also first request the record of the first block of a cell of a
// table, for how wide the table's columns are. For a block whose record
// states that it begins with a drop cap, the pager requests the capital's
// measures once it knows the capital's characters, or that the capital is a
// picture: after the run with an empty style and any style item before the
// capital, and before any run after it.
class BlockSetting {
 public:
  // The measures of the block whose head this is.
  virtual void MeasureBlock(const epub::SegmentBlock& block, BlockMeasures& measures) noexcept = 0;
  // The measures of a run of the block's text. The pager requests them where
  // a block's text begins, with an empty style, and at every style item.
  virtual void MeasureRun(const epub::SegmentBlock& block, const epub::RunStyle& run,
                          RunMeasures& measures) noexcept = 0;
  // The measures of a block's drop cap: `capital` is its characters, and
  // `run` is the style item they stand under, or an empty one.
  virtual void MeasureDropped(const epub::SegmentBlock& block, const epub::RunStyle& run, std::string_view capital,
                              DroppedMeasures& measures) noexcept = 0;
  // The measures of a block's drop cap that is a picture. `width` and
  // `height` are the picture's size as the document declares it, and
  // `picture` is what the chapter records about the file, or null if it
  // records nothing.
  virtual void MeasureDroppedPicture(const epub::SegmentBlock& block, const epub::StyleLength& width,
                                     const epub::StyleLength& height, const epub::SegmentPicture* picture,
                                     DroppedMeasures& measures) noexcept = 0;
  // How high the lines of a block that is a picture are. `width` and
  // `height` are the picture's size as the document declares it, and
  // `picture` is what the chapter records about the file, or null if it
  // records nothing.
  virtual std::uint16_t PictureHeight(const epub::SegmentBlock& block, const epub::StyleLength& width,
                                      const epub::StyleLength& height,
                                      const epub::SegmentPicture* picture) noexcept = 0;

 protected:
  ~BlockSetting() = default;  // Never destroyed through the interface.
};

// Receives a block's lines (ChapterPager::BeginLines()).
class ChapterLineSink {
 public:
  // Called for each line, in order. It must not call the pager.
  virtual void OnChapterLine(const ChapterLine& line) noexcept = 0;

 protected:
  ~ChapterLineSink() = default;  // Never destroyed through the interface.
};

// Gathers the characters of a drop cap that a block's record declares,
// from the front of the block's text as its items arrive, by the pager's
// rule (above). It gathers as many characters as the record states, where a
// character is a byte and the bytes after it that continue it, three more
// at the most. The capital stands under the style item that comes before its
// first character, and a style item after the first character, a picture or
// the block's end ends it early. A picture that comes before the capital's
// first character is the capital itself (TakesPicture()), and the caller ends
// the gathering there. The pager gathers a block's capital with this class,
// and code that reads the block again to draw it can use one to find the same
// capital.
class CapitalGatherer {
 public:
  // The most bytes a capital has: three characters of four bytes each.
  static constexpr std::size_t kMostBytes = 12;

  // Begins a block whose head is `head`, and starts gathering if its record
  // states that the block begins with a drop cap.
  void Begin(const epub::SegmentBlock& head) noexcept;
  // Whether it is still reading the capital's characters.
  bool Gathering() const noexcept { return gathering_; }
  // It has read at least one byte of the capital.
  bool Started() const noexcept { return size_ != 0; }
  // Whether a picture that arrives now is the capital: the block's record
  // states a drop cap, and none of the capital's characters has arrived.
  bool TakesPicture() const noexcept { return gathering_ && size_ == 0; }
  // Consumes the capital's characters from the front of `text`, and leaves
  // `text` with what comes after them.
  void Take(std::string_view& text) noexcept;
  // Records a style item before the capital's first character: the style
  // that the capital stands under.
  void Under(const epub::RunStyle& run) noexcept { run_ = run; }
  // Ends the capital, with as much of it as there is.
  void End() noexcept { gathering_ = false; }

  // The capital's characters, and the style item it stands under.
  std::string_view Capital() const noexcept { return {bytes_.data(), size_}; }
  const epub::RunStyle& Run() const noexcept { return run_; }

 private:
  bool gathering_ = false;
  std::uint8_t wanted_ = 0;  // How many more characters to gather,
  std::uint8_t goesOn_ = 0;  // and how many more bytes the current character may have.
  std::uint8_t size_ = 0;
  std::array<char, kMostBytes> bytes_{};
  epub::RunStyle run_;
};

class ChapterPager final : private TextLineSink {
 public:
  // The byte that stands for a picture among a block's characters.
  static constexpr char kPictureByte = 0x1A;
  // The fewest records for lines that it works with.
  static constexpr std::size_t kMinLines = 8;
  // For how many blocks it remembers what the next block needs.
  static constexpr std::size_t kBlocksRemembered = 4;
  // How many blocks' locations it keeps.
  static constexpr std::size_t kPlacesKept = 64;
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
  std::uint32_t BlocksFound() const noexcept { return blocksFound_; }
  std::uint32_t BlocksKnown() const noexcept { return blocksKnown_; }
  std::uint32_t BlocksPassed() const noexcept { return blocksPassed_; }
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
    kFinding,     // Going to a block: looking it up in the index,
    kPassHead,    // or reading through a block before it.
    kPassItems,   //
    kBeforeHead,  // The head of the block before, for what it passes to this block.
    kHead,        // This block's head.
    kItems,       // Its items, one after another.
    kCapital,     // Passing a capital that is not dropped to the setter.
    kText,        // Passing the block's text to the setter.
    kPictureSize,
    kPictureByte,
    kDroppedPicture,  // Reading the size of a picture that is the block's drop cap.
    kFinish,          // The setter is returning the last lines.
    kRowHead,         // The head of a block of a row, for where the row ends and how far its cells reach.
    kRowGive,         // Going up: passing each of a row's blocks after its first to the chooser with no line.
    kHeadInHand,      // Using the head of the block after a row, which the pager read to find where the row ended.
    kColumns,         // Reading the measures of a table's columns, for the row whose first block's head is held.
  };
  // What a block passes to the next block.
  struct Remembered {
    bool known = false;
    bool keepWithNext = false;
    std::uint16_t spaceAfter = 0;
    std::uint32_t block = 0;
  };

  // A row of a table: its blocks, and how the pager lays it out.
  struct Row {
    bool known = false;
    bool sideBySide = false;  // Laid out side by side; false if in order.
    std::uint32_t first = 0;
    std::uint32_t last = 0;
    std::uint16_t columns = 0;
  };
  // Where a block is, as far as rows are concerned: in no cell, in a cell of
  // a table that is in no cell, or in a cell of a deeper table.
  enum class InTable : std::uint8_t { kNo, kOuter, kDeeper };

  // Where a block is in the chapter's segment, as its head or the index
  // records it: 12 bytes. No chapter has a block numbered kNoBlock, which
  // marks a slot that holds no block.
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

  // Begins reading and laying out a block; and forgets what the pager held
  // of the block before.
  void StartBlock(std::uint32_t block) noexcept;
  void ResetBlock(std::uint32_t block) noexcept;
  // Goes to a block, and then on to `then`.
  void GoTo(std::uint32_t block, Feed then) noexcept;
  void FeedStep() noexcept;
  void StepFinding() noexcept;
  void StepPassing() noexcept;
  void StepBeforeHead() noexcept;
  void StepHead() noexcept;
  // Acts on the head of the current block, which the pager has read.
  void TakeHead() noexcept;
  void StepItems() noexcept;
  void GiveSetter(std::string_view& text, std::uint16_t style) noexcept;
  // Begins laying out the current block, with its lines as wide as the
  // record and the capital leave them. Returns false if the setter fails.
  bool BeginSetter() noexcept;
  // Called once the capital is known, as much of it as there is: requests
  // its measures from the setting, and begins laying out the block. Returns
  // false if that failed.
  bool SettleCapital() noexcept;
  // Reads from the chapter what it records about the picture that the pager
  // is at, if the picture is one of the book's. Returns false if the read
  // failed.
  bool ReadPictureSize(epub::SegmentPicture& sized, bool& found) noexcept;
  void Remember(std::uint32_t block, bool keepWithNext, std::uint16_t spaceAfter) noexcept;
  const Remembered* Recall(std::uint32_t block) const noexcept;
  // Keeps where a block is, and looks a block up among those kept.
  void Keep(std::uint32_t block, std::uint32_t offset, std::uint32_t charactersBefore) noexcept;
  const Kept* PlaceOf(std::uint32_t block) const noexcept;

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
  // Shares the page's text width among the row's columns. Returns false if
  // they would be too narrow.
  bool ShareColumns() noexcept;
  // Called once the pager has read the current block's head. Returns false
  // if the pager lays out the block as any other block, and true if the work
  // goes another way (laying out the block's row from its first block).
  bool EnterRow() noexcept;
  // Lays out a row side by side, from its first block, in `columns`
  // columns. With 0 columns, the pager first reads the row's heads to find
  // how far its cells reach. `inHand` is true where the pager holds the
  // first block's head and lays out the row from it.
  void StartRow(std::uint32_t first, std::uint16_t columns, bool inHand) noexcept;
  // Called once the pager has read a block's head while laying out a row
  // side by side. Returns false if the block belongs in a cell of the row,
  // and true if the row ended before it or must be laid out in order.
  bool RowHead() noexcept;
  // Reads the heads of the table's first row, to where the row ends, to find
  // how far its cells reach; and then lays out the row.
  void PassRowBlock() noexcept;
  void StepRowHead() noexcept;
  void RowScanned() noexcept;
  void RowInOrder() noexcept;
  // For a block of the row being laid out side by side: works out how wide
  // the current block's lines are, and where. Returns false if the row's
  // columns would be too narrow, which the row's first block decides.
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

  // Reading: which block the segment reader will read next, if the pager knows;
  // and the block that the pager is going to.
  bool placed_ = false;
  std::uint32_t nextBlock_ = 0;
  std::uint32_t goingTo_ = 0;
  std::uint32_t passing_ = 0;
  Feed then_ = Feed::kIdle;
  std::array<Remembered, kBlocksRemembered> remembered_{};
  std::size_t rememberNext_ = 0;
  std::array<Kept, kPlacesKept> kept_{};
  std::size_t keepNext_ = 0;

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
  std::string_view text_;       // What is left of the current text item. It points into the segment reader's page.
  std::string_view picture_;    // What is left of the byte that stands for a picture.
  bool somethingSeen_ = false;  // Text or a picture has appeared in the block.
  std::uint16_t pictureNumber_ = 0;
  epub::StyleLength pictureWidth_;
  epub::StyleLength pictureHeight_;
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
  bool rowScanning_ = false;        // The pager is reading its heads for how far its cells reach,
  std::uint32_t rowAt_ = 0;         // the block whose head it is reading.
  bool headAfterRow_ = false;       // The held head is that of the block after the row.
  std::uint32_t rowFrom_ = 0;       // The block whose head led to the row, the location the pager began it from,
  bool hasFromPlace_ = false;       //
  Kept fromPlace_;                  //
  bool hasFromBefore_ = false;      // and what the block before it passed to it.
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
  std::uint8_t rowFlags_ = 0;     // and the flags it keeps from its first line.
  bool rowTooHigh_ = false;       // It is higher than the page, or has more lines than there are records.
  std::uint16_t cellColumn_ = 0;  // The current cell: its column,
  bool cellFirst_ = false;        // whether the current block is its first,
  std::uint32_t cellHeight_ = 0;  // and how far down its lines reach so far.
  std::uint16_t cellLeft_ = 0;    // Where the current block's lines are, and how wide.
  std::uint16_t cellRoom_ = 0;    //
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
