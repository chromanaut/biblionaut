#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "epub/css_rules.h"
#include "epub/style_stack.h"
#include "epub/xml.h"

// A document's blocks.
//
// A StyleStack (style_stack.h) reports the style that each element of a
// document resolves to. A DocumentBlocks walks through the document together
// with one. Its caller reports to it when each element opens and closes and
// where text or a picture occurs. It reports what a bundle keeps of the
// document:
// where each block of text begins and ends, the block's kind and its record,
// and how the text at any point is styled. It stores none of the text, and
// writes nothing.
//
// The rules it follows:
//
//   - The content makes a block, not an element. When no block is open, a block
//     begins at the first text that is more than white space, or at a picture
//     or a `br`. The block ends where a block element opens or closes. So an
//     element that contains only blocks makes no block of its own. Text
//     directly inside a `div`, an `li` or a `td` is a block. Text beside blocks
//     in one element makes one block before them and another after them. An
//     empty element makes no block.
//   - Text that the book hides (ElementStyle::ShowsText()) begins no block and
//     is part of none, white space included, and neither is a hidden picture
//     (ElementStyle::ShowsPictures()). The element around it still ends blocks,
//     has its margins, its padding, its height and its page breaks, takes its
//     number in its list and has its place in its table, as an element with
//     nothing in it does. A hidden item's marker is none, and a hidden `hr` is a
//     rule with no line. Elements inside a hidden element can be shown.
//   - A block's kind comes from the nearest enclosing element that names one. A
//     block inside `h1` to `h6` is a heading, with its level. The first block
//     that begins inside an item of a list, however deeply nested, is a list
//     item, and the first block that begins inside a `td` or a `th` is a table
//     cell. Any other block is a paragraph, including the later blocks of an
//     item or a cell. An `hr` is a block by itself, a rule. The rule's record
//     holds whether the book shows it as a line, which is whether the
//     StyleStack reports a line along the top or the bottom of its `hr`.
//   - The first block that begins inside an item of a list has the item's
//     marker and number, whatever its kind. An item's number is one more than
//     the number of the item before it in its list, and the first item's number
//     is the list's `start`, or 1, unless the item's own `value` sets another.
//   - Where that block is also the first block of items around the item, as
//     in a list nested directly in an item, it also has their markers and
//     numbers, from the nearest outward, and for each how far the block's start
//     side is in from that item's. A browser draws all of them beside the
//     block's first line, each outside its own item. The block has at most
//     kMostOuterMarkers such markers, and leaves out each that is none.
//     MarkersLeftOut() counts each marker that it leaves out beyond those.
//   - An item that closes with nothing in it, and whose marker is not none, is
//     a block of one empty line, so that its marker shows, as it does in a
//     browser. A rule in it is nothing, but an `hr` that is itself an item is
//     a rule, and no empty line follows it.
//   - An `ol` with a `reversed` attribute counts down: each item's number is
//     one less than the number of the item before it. Its first item's number
//     is its `start`, or else the number of items in the list, as HTML
//     specifies. DocumentBlocks reads a document once, so it learns that number
//     only at the list's end: for a reversed list with no `start`, the caller
//     reads the document a second time (NeedsAgain()). DocumentBlocks keeps the
//     counts of the first kMostCountedLists such lists in a document. A list
//     that counts down from a count it does not have numbers its items as a
//     list that is not reversed does, and ListsLeftOut() counts it.
//   - `br` ends a line of the open block. When no block is open, a `br` begins
//     one, which produces the empty line that books mean by it, unless the `br`
//     is hidden.
//   - `wbr` is a place where a line of the open block may end. It begins no
//     block, and a hidden one is nothing.
//   - A block's lines (their alignment, their size, the spacing between them,
//     the first line's indent, their direction and their white space) follow
//     the nearest enclosing block element. Where that element's text size is
//     zero, which hides its own text, the block has the size of the text or the
//     picture that begins it, because the sizes of its text are relative to it.
//   - Each side of a block has the sum of the margins and the paddings of every
//     block element that contains it.
//   - The space above a block is the largest of the margins that meet there,
//     which is CSS's own rule. The margins that meet are the bottom margins of
//     the elements that closed since the block before and the top margins of
//     the elements that opened. When some of them are negative, the space is
//     the largest positive margin plus the most negative one. When their units
//     differ, DocumentBlocks compares them at 16 pixels to the em and a page 30
//     em wide, and the winning margin keeps the unit it was written in.
//     DocumentBlocks adds padding to the space, and the padding keeps apart the
//     margins on either side of it. It adds the height that the book gave an
//     empty element the same way. The record of the block below the space
//     carries all of it, and no record carries a space below a block.
//   - A block element with a width in percent and `auto` for both side margins
//     is a column in the middle of the page, and the block elements inside it
//     stand in that column: DocumentBlocks adds what is left beside the column,
//     half to each side, to the sides of their blocks. It does not do so for a
//     width in any other unit, for a table, or for anything inside a table. The
//     record of a block directly inside the centered element has the width
//     instead.
//   - DocumentBlocks records a page break after a block as a page break before
//     the block that follows.
//   - A block's record says that it is kept with the block before it where CSS
//     allows no page to end between the two: where an element that is kept
//     with what follows it (`break-after: avoid`, or a heading) closed between
//     them, where one that is kept with what precedes it (`break-before:
//     avoid`) opened between them and has the block as its first, and where
//     both are inside one element that is kept together (`break-inside:
//     avoid`). The record of a block directly inside an element that is kept
//     with what follows it says so itself, and then the next block's record
//     does not repeat it. A block inside an element that is kept together is
//     kept together too.
//   - A block that begins inside a table cell (a `td` or a `th` that is a block
//     element) records where the cell is. It records which table of the
//     document the cell is in, counted from 0 in the order the tables open; its
//     row, counted from 0 in the order the table's `tr` elements open, whatever
//     row group each is in; and its column, which is the first column of its
//     row that no cell of a row above holds by its `rowspan`, as HTML lays out
//     a table. It also records the cell's `rowspan` and `colspan` (1 for
//     anything but a whole number of at least 1 written in at most nine digits,
//     and 255 for any such number above 255), whether the cell is a `th`, and
//     how deeply its table is nested in tables, 1 for a table in no other. A
//     block in a cell of a table nested inside a cell has the inner cell, and a
//     block in the inner table but outside its cells has the outer cell. A row
//     group (`thead`, `tbody`, `tfoot`) ends the rowspans of the rows before
//     it. A cell outside any row is in the first row, and a cell inside a cell
//     of the same table is part of that cell. DocumentBlocks recognizes tables
//     by their elements' names: it does not follow a sheet that makes another
//     element a table (`display: table`).
//   - DocumentBlocks tracks tables nested up to kMostOpenTables deep, and
//     rowspans over the first kMostTableColumns columns of each. It treats a
//     table nested deeper than that as no table (its blocks have the cell
//     around it), and a rowspan beyond those columns holds nothing in the rows
//     below. TablesLeftOut() counts each such table and rowspan.
//   - A block has the first-letter style of the nearest enclosing element that
//     has one and whose first block it is. A block also records that it begins
//     floated if its first text is inside a floated inline element. Those are
//     the two ways a book writes a drop cap.
//   - An `svg` written in the document is a drawing (IsDrawing()), and nothing
//     draws one: of everything inside it, only its pictures are shown. Its
//     text, its line ends and its rules are not, as they are part of the
//     drawing. The elements inside it still end and begin blocks as their
//     display says. DrawingsLeftOut() counts each drawing that has text, a
//     line end or a rule inside it, or no picture, except for what the book
//     hides.
//   - A block that begins inside a note is a note's text, and its record says
//     so. A note is an element that the book marks as one: its prefixed `type`
//     (`epub:type`) has the word `footnote`, `endnote` or `rearnote`, or its
//     `role` has the word `doc-footnote` or `doc-endnote`, as the EPUB and
//     DPUB-ARIA vocabularies name a note. The bare word `note` does not: books
//     mark callout boxes and sections about their sources with it. The words
//     that name a whole list of
//     notes (`footnotes`, `endnotes`, `doc-endnotes`) do not, so the heading of
//     such a list is not a note's text. A block that began before a note opened
//     is not a note's text, and a note's text is reported where the book puts
//     it, like any other.
//
// It does not report anything about the text itself, links, a picture's size,
// the widths of a table's columns, or what a drawing draws. The code that
// writes a chapter handles the first four.

namespace bn::epub {

// What a block is.
enum class BlockKind : std::uint8_t {
  kParagraph,
  kHeading,
  kListItem,
  kRule,
  kTableCell,
};

inline constexpr std::size_t kBlockKinds = 5;

// Whether an element is a picture: an `img`, or an SVG `image` with or without
// a prefix (`svg:image`), in letters of either case.
bool IsPicture(std::string_view name) noexcept;

// Whether an element is a drawing: an `svg`, with or without a prefix
// (`svg:svg`), in letters of either case.
bool IsDrawing(std::string_view name) noexcept;

// "paragraph", "heading", "list-item", "rule", "table-cell".
const char* BlockKindName(BlockKind kind) noexcept;

// The marker of an item around the item whose marker a block has, where the
// block is the first block of both (BlockRecord::outer).
struct BlockOuterMarker {
  StyleMarker marker = StyleMarker::kNone;
  std::int32_t number = 0;
  // How far the block's start side is in from the item's: the margins and
  // paddings of the block elements between them, added up.
  StyleLength offset;
};

// What DocumentBlocks reports of a block as it begins: its record, as a bundle
// keeps one. A "from the book" field beside a value records whether a sheet or
// the document's own attributes set the value, rather than the element itself.
struct BlockRecord {
  BlockKind kind = BlockKind::kParagraph;
  std::uint8_t headingLevel = 0;  // 1 to 6 for a heading, and 0 otherwise.

  // Its lines.
  StyleAlign align = StyleAlign::kUnset;
  bool alignFromBook = false;
  bool rightToLeft = false;
  bool spacesAsWritten = false;  // StyleWhiteSpace::kAsWritten.
  std::uint16_t size = 1000;     // Thousandths of the reader's text size.
  bool sizeFromBook = false;
  StyleLineHeight lineHeight;
  bool lineHeightFromBook = false;
  bool hasIndent = false;
  StyleLength indent;
  bool indentFromBook = false;

  // The space around it. The space above counts as the book's if the margin
  // that won, or a padding or a height that was added, was the book's. A side
  // counts as the book's if any part of its sum was.
  StyleLength marginLeft;
  StyleLength marginRight;
  bool marginLeftFromBook = false;
  bool marginRightFromBook = false;
  StyleLength spaceBefore;
  bool spaceBeforeFromBook = false;

  // Where a page may break, and the rest.
  bool breakBefore = false;       // A page ends before it.
  bool keepWithPrevious = false;  // No page ends between it and the block before, whose keepWithNext is false.
  bool keepWithPreviousFromBook = false;
  bool keepWithNext = false;  // No page ends between it and what follows.
  bool keepWithNextFromBook = false;
  bool keepTogether = false;  // No page ends inside it.
  bool floated = false;       // It is inside a floated block element.
  bool note = false;          // It is a note's text: it began inside a note.
  bool noteStart = false;     // The previous block belonged to a different container.
  // Its element has a width and `auto` for both side margins, which is how a
  // book centers a block; and that width.
  bool centred = false;
  StyleLength width;
  // For a rule: whether a line is drawn for it, which is whether its `hr` has a
  // line along its top or its bottom (StyleStack's borders), and whether the
  // book set either of those.
  bool ruleLine = false;
  bool ruleLineFromBook = false;

  // Its depth in quotations (`blockquote`) and in lists, at most 255.
  std::uint8_t quoteDepth = 0;
  std::uint8_t listDepth = 0;
  // For the first block of a list item: the marker before it, which may be
  // none, and the item's number.
  bool hasMarker = false;
  StyleMarker marker = StyleMarker::kNone;
  bool markerFromBook = false;
  std::int32_t number = 0;
  // With the marker: the markers of the items around that item whose first
  // block it also is, from the nearest outward, leaving out each marker that
  // is none; and how many there are.
  std::uint8_t outerMarkers = 0;
  std::array<BlockOuterMarker, kMostOuterMarkers> outer{};

  // Whether a rule set the style of its first letter, that style, and whether
  // that rule floats the letter; and whether its first text is inside a floated
  // inline element.
  bool hasFirstLetter = false;
  TextStyle firstLetter;
  bool firstLetterFloated = false;
  bool beginsFloated = false;

  // Whether it is inside a table cell: which table of the document, the cell's
  // row and column, its spans, whether it is a header cell, and how deeply its
  // table is nested in tables.
  bool inCell = false;
  std::uint16_t table = 0;
  std::uint16_t row = 0;
  std::uint16_t column = 0;
  std::uint8_t rowSpan = 1;
  std::uint8_t columnSpan = 1;
  bool headerCell = false;
  std::uint8_t tableDepth = 0;
  // For the outermost table that has a cell open, which is the cell's own table
  // where tableDepth is 1: which table of the document it is, and the row of
  // its open cell.
  std::uint16_t outerTable = 0;
  std::uint16_t outerRow = 0;
};

// What a call changed in the document's blocks, in the order of these fields.
struct BlockChange {
  bool ends = false;  // The block that was open ends.
  // A block of one empty line begins and ends: that of an item of a list that
  // closes with nothing in it, which shows the item's marker. Record() is its
  // record.
  bool empty = false;
  bool begins = false;     // A block begins: Record() is its record.
  bool lineEnds = false;   // A line of the open block ends (`br`).
  bool mayEnd = false;     // A line of the open block may end here (`wbr`).
  bool floatEnds = false;  // The floated text the open block began with ends.
  // A block element opened or closed, whether or not a block was open: nothing
  // met since the last block can be part of the next.
  bool boundary = false;
  // For text and a picture: whether it is part of the open block. False for
  // anything inside an element of `display: none`, for text and pictures that
  // the book hides in another way, and for white space where no block is open.
  bool shown = false;
};

// Call Begin() once for a document. Then call Open() and Close() for each
// element as its parser reports it, with the style a cascade computed for it,
// and Text() or Picture() where text or a picture occurs. If NeedsAgain() then
// returns true, call BeginAgain() and walk through the document again: the
// blocks of the second walk are the document's blocks.
//
// One call does the work of the StyleStack's call for the element, reads each
// byte of a text at most once, and where a block begins, looks once at each
// kept open element, and once more at one of them. Nothing in a document or a
// sheet can make it do more than MostWorkFor() returns.
class DocumentBlocks final {
 public:
  // The memory for one open element: the StyleStack's part, and this class's.
  static constexpr std::size_t kOwnLevelBytes = 48;
  static constexpr std::size_t kLevelBytes = StyleStack::kLevelBytes + kOwnLevelBytes;
  // The most open elements it keeps, however much memory it is given.
  static constexpr std::size_t kMaxLevels = 255;
  // The deepest nesting of tables it tracks, and the number of columns of each
  // table over which it tracks rowspans.
  static constexpr std::size_t kMostOpenTables = 4;
  static constexpr std::size_t kMostTableColumns = 64;
  // The most reversed lists with no `start` in a document whose items it
  // counts.
  static constexpr std::size_t kMostCountedLists = 16;

  // `memory` holds StyleStack::kLanguagesBytes for the languages' tags,
  // followed by kLevelBytes for each open element: Levels() of them fit. The
  // StyleStack counts an element nested deeper than that, and the element
  // inherits the values of the deepest kept element. Such an element, if it is
  // a block element, still ends the open block when it opens. It also ends the
  // open block when it closes, if it is among the first 64 levels that deep.
  // What it sets when it opens still counts: its top margin and padding, a page
  // break before it, and its first-letter style. What would have waited until
  // it closed does not count, and neither do its sides or the kind it would
  // assign a block.
  explicit DocumentBlocks(std::span<std::uint8_t> memory) noexcept;

  DocumentBlocks(const DocumentBlocks&) = delete;
  DocumentBlocks& operator=(const DocumentBlocks&) = delete;
  ~DocumentBlocks() = default;

  // Begins a document: no element and no block is open. It forgets the counts
  // of items of the document before.
  void Begin() noexcept;
  // Begins the same document again, for a second walk through it. It keeps the
  // counts of items that it made in the walk before, and numbers the items of
  // each reversed list with no `start` down from its count.
  void BeginAgain() noexcept;
  // Whether a reversed list with no `start` has opened since Begin(): the
  // numbers of its items are not right until a second walk, from BeginAgain().
  // Always false after BeginAgain().
  bool NeedsAgain() const noexcept { return needsAgain_; }

  // An element opens. `style` is what a cascade computed for it, and
  // `firstLetter` is what the cascade computed for its first letter. Sets
  // `said` to the style the element resolves to, as StyleStack::Open() does.
  BlockChange Open(std::string_view name, const XmlAttributes& attributes, const CssStyle& style,
                   const CssStyle& firstLetter, ElementStyle& said) noexcept;
  // The most recently opened element that is still open closes.
  BlockChange Close() noexcept;
  // Text occurs, in any number of pieces, split anywhere.
  BlockChange Text(std::string_view text) noexcept;
  // A picture occurs, which the caller recognizes (IsPicture()): it counts as
  // text that is more than white space.
  BlockChange Picture() noexcept;

  // Whether a block is open, and its record, which stays valid until the next
  // block begins.
  bool HasBlock() const noexcept { return open_; }
  const BlockRecord& Record() const noexcept { return record_; }
  // The style of text at the document's current position; what becomes of
  // its white space; and whether text there is shown nowhere: inside a
  // drawing or an element of `display: none`, or where the book hides it in
  // another way.
  TextStyle TextNow() const noexcept;
  StyleWhiteSpace WhiteSpaceNow() const noexcept;
  bool InNothing() const noexcept { return hiddenFrom_ != kNone || drawingFrom_ != kNone || HidesText(); }

  // The StyleStack that it walks through the document with: for the languages'
  // tags, and for what it could not accept as written.
  const StyleStack& Styles() const noexcept { return stack_; }
  std::size_t Depth() const noexcept { return stack_.Depth(); }
  std::size_t Levels() const noexcept { return levels_; }

  // The most work one call does for an element with `attributes` attributes, or
  // a text of `textBytes` bytes, with `levels` open elements kept. On top of
  // what the StyleStack counts, each of these is one piece of work: an
  // attribute read for whether its element is a note, an attribute read for a
  // list's first number or an item's own number, a byte of text read, an open
  // element examined where a block begins, one of them examined again for
  // whether the block before is inside it too, and an open table or one of its
  // columns examined.
  static constexpr std::uint32_t MostWorkFor(std::size_t attributes, std::size_t textBytes,
                                             std::size_t levels) noexcept {
    return static_cast<std::uint32_t>(StyleStack::MostWorkFor(attributes) + (2 * attributes) + textBytes + levels + 1 +
                                      (2 * kMostTableColumns) + kMostOpenTables);
  }
  // The work the last call did.
  std::uint32_t Work() const noexcept { return work_; }
  // Tables nested deeper than it tracks, and rowspans beyond the columns it
  // tracks, in the document so far.
  std::uint32_t TablesLeftOut() const noexcept { return tablesLeftOut_; }
  // Reversed lists with no `start` in the document so far whose count of items
  // it does not have, and whose items it numbers up from 1: in a first walk,
  // those past the first kMostCountedLists; in a second, those that the first
  // walk did not count.
  std::uint32_t ListsLeftOut() const noexcept { return listsLeftOut_; }
  // Drawings that closed with text, a line end or a rule inside them, or with
  // no picture, in the document so far.
  std::uint32_t DrawingsLeftOut() const noexcept { return drawingsLeftOut_; }
  // Markers of outer items that blocks left out, beyond the kMostOuterMarkers
  // that a block has, in the document so far.
  std::uint32_t MarkersLeftOut() const noexcept { return markersLeftOut_; }

 private:
  struct Level;
  // An open table: its number, its rows, where its next cell goes, and up to
  // which row a cell of a row above holds each column (one more than the last
  // row it holds, capped at 65535, or 0 for none); the depths of the table's
  // element, its row group and its cell; and where the open cell is.
  struct OpenTable {
    std::uint32_t rows = 0;  // Rows begun.
    std::uint32_t nextColumn = 0;
    std::array<std::uint16_t, kMostTableColumns> heldThrough{};
    std::size_t at = 0;
    std::size_t groupAt = static_cast<std::size_t>(-1);
    std::size_t cellAt = static_cast<std::size_t>(-1);
    std::uint16_t number = 0;
    std::uint16_t row = 0;
    std::uint16_t column = 0;
    std::uint8_t rowSpan = 1;
    std::uint8_t columnSpan = 1;
    bool header = false;
  };
  void BeginWalk() noexcept;
  // Sets the number of a list, or of an item and the next number of its list.
  void SetNumbers(std::string_view name, const XmlAttributes& attributes, bool list, Level& level) noexcept;
  void OpenTablePart(std::string_view name, const XmlAttributes& attributes, std::size_t index, bool block) noexcept;
  void CloseTablePart(std::size_t index) noexcept;
  void BeginRow(OpenTable& table) noexcept;

  // Whether the book hides text at the document's current position, or a
  // picture that is the innermost open element, in a way other than
  // `display: none`.
  bool HidesText() const noexcept { return stack_.Depth() != 0 && !stack_.ShowsText(stack_.Depth() - 1); }
  bool HidesPicture() const noexcept { return stack_.Depth() != 0 && !stack_.ShowsPictures(stack_.Depth() - 1); }

  static std::span<std::uint8_t> ForStyles(std::span<std::uint8_t> memory) noexcept;
  Level Load(std::size_t index) const noexcept;
  void Store(std::size_t index, const Level& level) noexcept;
  // Adds a margin to those that meet at the document's current position
  // (Join()); or adds a padding or a height there, which ends their meeting
  // (Add()).
  void Join(const StyleLength& margin, bool fromBook) noexcept;
  void Add(const StyleLength& length, bool fromBook) noexcept;
  void Settle() noexcept;
  // Something that belongs in a block occurs: begins a block if none is open,
  // and returns whether it began one.
  bool BeginIfNone() noexcept;
  void BeginBlock(bool rule) noexcept;
  void EndBlock(BlockChange& change) noexcept;

  StyleStack stack_;
  std::uint8_t* memory_ = nullptr;  // This class's part of the levels.
  std::size_t levels_ = 0;

  bool open_ = false;
  // Up to kMaxLevels marked containers can be open. Closing the one
  // that held the previous block invalidates its depth, even if another
  // note opens at that same depth before the next block begins.
  std::uint8_t notes_ = 0;
  std::uint8_t previousNote_ = 0;
  BlockRecord record_;
  // The space gathered since the last block began: what is settled, and, of the
  // margins that now meet, the largest positive one and the most negative one,
  // each with its measure.
  StyleLength space_;
  bool spaceFromBook_ = false;
  StyleLength above_;
  StyleLength below_;
  std::int32_t aboveMeasure_ = 0;
  std::int32_t belowMeasure_ = 0;
  bool aboveFromBook_ = false;
  bool belowFromBook_ = false;
  bool zeroFromBook_ = false;  // A zero margin among them is the book's.
  bool breakPending_ = false;  // A page is to end before the next block.
  // Whether a block has begun in the document. Whether an element that is kept
  // with what follows it has closed since the last one began, and whether the
  // book, not the element's type, says that of one that has.
  bool anyBegun_ = false;
  bool keepPending_ = false;
  bool keepPendingFromBook_ = false;

  static constexpr std::size_t kNone = static_cast<std::size_t>(-1);
  // How many of the open elements, from the outermost, the last block to begin
  // is inside.
  std::size_t begun_ = 0;
  // The outermost open element that is kept with what precedes it and in which
  // no block has begun.
  std::size_t keepAt_ = kNone;
  // How many elements were open when a hidden element opened.
  std::size_t hiddenFrom_ = kNone;
  // How many elements were open when the outermost open drawing opened; and
  // whether something inside it was not shown, and whether a picture was.
  std::size_t drawingFrom_ = kNone;
  bool drawingDropped_ = false;
  bool drawingPictured_ = false;
  // How many of the open elements, from the outermost, have something in
  // them: a block that began, or a height that was added.
  std::size_t filled_ = 0;
  // The element whose first-letter style waits for a block, and that style.
  std::size_t letterAt_ = kNone;
  TextStyle letter_;
  bool letterFloated_ = false;
  // The floated inline element that opened where no block was open; and whether
  // the open block began inside it.
  std::size_t floatAt_ = kNone;
  bool floatOpen_ = false;
  // For each of the first 64 elements nested deeper than the kept levels,
  // whether it is a block element.
  std::uint64_t deepBlocks_ = 0;
  std::uint32_t work_ = 0;

  // The open tables that it tracks, the first open table that it does not
  // track, and how many tables have opened in the document.
  std::array<OpenTable, kMostOpenTables> tables_{};
  std::size_t openTables_ = 0;
  std::size_t untrackedFrom_ = kNone;
  std::uint32_t tablesBegun_ = 0;
  std::uint32_t tablesLeftOut_ = 0;
  // How many drawings it has left out (DrawingsLeftOut()).
  std::uint32_t drawingsLeftOut_ = 0;

  // The counts of items of the reversed lists with no `start`, in the order
  // in which they open, and how many of them the first walk counted; how many
  // such lists have opened in this walk, and how many of them it numbers up;
  // whether this walk is a second one; and whether such a list opened in a
  // first walk.
  std::array<std::int32_t, kMostCountedLists> counts_{};
  std::uint32_t counted_ = 0;
  std::uint32_t listsBegun_ = 0;
  std::uint32_t listsLeftOut_ = 0;
  std::uint32_t markersLeftOut_ = 0;
  bool again_ = false;
  bool needsAgain_ = false;
};

}  // namespace bn::epub
