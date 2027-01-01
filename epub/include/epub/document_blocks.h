#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "epub/css_rules.h"
#include "epub/style_stack.h"
#include "epub/xml.h"

namespace bn::epub {

enum class BlockKind : std::uint8_t {
  kParagraph,
  kHeading,
  kListItem,
  kRule,
  kTableCell,
};

inline constexpr std::size_t kBlockKinds = 5;

// Returns whether an element is a picture: an `img`, or an SVG `image` with or
// without a prefix (`svg:image`). Ignores the case of ASCII letters.
bool IsPicture(std::string_view name) noexcept;

// Returns whether an element is a drawing: an `svg`, with or without a prefix
// (`svg:svg`). Ignores the case of ASCII letters.
bool IsDrawing(std::string_view name) noexcept;

// Returns "paragraph", "heading", "list-item", "rule", or "table-cell".
const char* BlockKindName(BlockKind kind) noexcept;

// The marker of an outer list item, for a block that is the first block of that
// item and also of an item inside it (BlockRecord::outer).
struct BlockOuterMarker {
  StyleMarker marker = StyleMarker::kNone;
  std::int32_t number = 0;
  // The distance from the item's start side to the block's: the sum of the
  // margins and paddings of the block elements between them.
  StyleLength offset;
};

// The kind and the layout of a block. docs/document-blocks.md explains how
// DocumentBlocks finds each value. A `...FromBook` field states whether the
// book set the value, in a style sheet or an attribute. If it is false, the
// value is a default of the element's type.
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

  // The space around it. docs/document-blocks.md (Values that the book set)
  // explains the `...FromBook` fields of these sums.
  StyleLength marginLeft;
  StyleLength marginRight;
  bool marginLeftFromBook = false;
  bool marginRightFromBook = false;
  StyleLength spaceBefore;
  bool spaceBeforeFromBook = false;

  // Page breaks, floats, notes, centering, and rules.
  bool breakBefore = false;       // A page ends before it.
  bool keepWithPrevious = false;  // No page ends between it and the previous block, whose keepWithNext is false.
  bool keepWithPreviousFromBook = false;
  bool keepWithNext = false;  // No page ends between it and the next block.
  bool keepWithNextFromBook = false;
  bool keepTogether = false;  // No page ends inside it.
  bool floated = false;       // It is inside a floated block element.
  bool note = false;          // It is a note's text: it began inside a note.
  bool noteStart = false;     // It is a note's text, and the previous block was not in the same innermost note.
  // Whether the block element directly around it is centered, by a width and
  // `auto` for both side margins. Then, that width.
  bool centred = false;
  StyleLength width;
  // For a rule: whether it shows a line, which is a border along the top or the
  // bottom of its `hr`, and whether the book set either border.
  bool ruleLine = false;
  bool ruleLineFromBook = false;

  // The number of quotations (`blockquote`) and of lists around it, at most
  // 255.
  std::uint8_t quoteDepth = 0;
  std::uint8_t listDepth = 0;
  // For the first block of a list item: the item's marker, which may be kNone,
  // and its number.
  bool hasMarker = false;
  StyleMarker marker = StyleMarker::kNone;
  bool markerFromBook = false;
  std::int32_t number = 0;
  // If it is also the first block of outer items: the number of their markers
  // in the record, and those markers, beginning with the nearest. The record
  // leaves out markers that are kNone.
  std::uint8_t outerMarkers = 0;
  std::array<BlockOuterMarker, kMostOuterMarkers> outer{};

  // Whether the book styles its first letter, that style, and whether the style
  // floats the letter. Then, whether the block begins inside a floated inline
  // element.
  bool hasFirstLetter = false;
  TextStyle firstLetter;
  bool firstLetterFloated = false;
  bool beginsFloated = false;

  // Whether it is inside a table cell. Then, the position of that cell. The
  // table's number in the document, the row, and the column count from 0, and
  // the table's nesting depth counts from 1. A header cell is a `th`.
  bool inCell = false;
  std::uint16_t table = 0;
  std::uint16_t row = 0;
  std::uint16_t column = 0;
  std::uint8_t rowSpan = 1;
  std::uint8_t columnSpan = 1;
  bool headerCell = false;
  std::uint8_t tableDepth = 0;
  // The number of the outermost table that has an open cell, and the row of
  // that cell. This is the same table if tableDepth is 1.
  std::uint16_t outerTable = 0;
  std::uint16_t outerRow = 0;
};

// The changes that a call made. Handle them in the order of these fields.
struct BlockChange {
  bool ends = false;  // The open block ends.
  // A block of one empty line begins and ends, for an empty list item whose
  // marker shows. Record() is its record.
  bool empty = false;
  bool begins = false;     // A block begins. Record() is its record.
  bool lineEnds = false;   // A line of the open block ends (`br`).
  bool mayEnd = false;     // A line of the open block may end here (`wbr`).
  bool floatEnds = false;  // The floated text that began the open block ends.
  // A block element opened or closed, whether or not a block was open. White
  // space before it cannot be part of the next block.
  bool boundary = false;
  // For text or a picture: whether it is part of the open block. False for text
  // and pictures that the book hides, for the text of a drawing, and for white
  // space if no block is open.
  bool shown = false;
};

// Finds the blocks of text in a document, and the layout of each block, from
// the document's elements and the styles that a CssCascade returns for them.
// docs/document-blocks.md explains the rules.
//
// Call Begin(). Then report the document in order, as the parser does: Open()
// and Close() for each element, Text() for each text, and Picture() after the
// Open() of each picture. Each call returns what it changed. A block that is
// open at the end of the document stays open (HasBlock()).
//
// If NeedsAgain() then returns true, call BeginAgain() and report the whole
// document again. Use the blocks of the second walk, because the numbers of
// some list items are wrong in the first.
//
// It stores none of the text. No call does more work than MostWorkFor()
// returns.
//
// Used by one task at a time.
class DocumentBlocks final {
 public:
  // The bytes for one open element: this class's part, and the sum with the
  // StyleStack's part.
  static constexpr std::size_t kOwnLevelBytes = 48;
  static constexpr std::size_t kLevelBytes = StyleStack::kLevelBytes + kOwnLevelBytes;
  // The most open elements that it keeps, however much memory it has.
  static constexpr std::size_t kMaxLevels = 255;
  // The most nested tables that it tracks, and the number of columns of each in
  // which it tracks rowspans.
  static constexpr std::size_t kMostOpenTables = 4;
  static constexpr std::size_t kMostTableColumns = 64;
  // The most reversed lists without a `start` in a document whose items it
  // counts.
  static constexpr std::size_t kMostCountedLists = 16;

  // `memory` must outlast this object. It needs StyleStack::kLanguagesBytes,
  // and kLevelBytes for each open element to keep. If not even one element
  // fits, Levels() is 0. An element nested deeper than Levels() has only part
  // of its effect (docs/document-blocks.md, Memory and limits).
  explicit DocumentBlocks(std::span<std::uint8_t> memory) noexcept;

  DocumentBlocks(const DocumentBlocks&) = delete;
  DocumentBlocks& operator=(const DocumentBlocks&) = delete;
  ~DocumentBlocks() = default;

  // Begins a document, with no open element and no open block.
  void Begin() noexcept;
  // Begins a second walk through the same document. It uses the first walk's
  // counts to number the items of reversed lists.
  void BeginAgain() noexcept;
  // Returns whether the document needs a second walk, because a reversed list
  // without a `start` has opened since Begin(). Always false after
  // BeginAgain().
  bool NeedsAgain() const noexcept { return needsAgain_; }

  // Opens an element. `style` and `firstLetter` are the styles that the cascade
  // returned for the element and for its first letter. Sets `said` to the
  // element's computed style, as StyleStack::Open() does.
  BlockChange Open(std::string_view name, const XmlAttributes& attributes, const CssStyle& style,
                   const CssStyle& firstLetter, ElementStyle& said) noexcept;
  // Closes the most recently opened element that is still open.
  BlockChange Close() noexcept;
  // Reports text at the current position. The caller may split it anywhere.
  BlockChange Text(std::string_view text) noexcept;
  // Reports that the innermost open element is a picture (IsPicture()).
  BlockChange Picture() noexcept;

  // Returns whether a block is open, and the record of the last block that
  // began.
  bool HasBlock() const noexcept { return open_; }
  const BlockRecord& Record() const noexcept { return record_; }
  // These functions describe text at the current position. They return its
  // style, how to treat its white space, and whether DocumentBlocks leaves it
  // out, because it is in a drawing or the book hides it.
  TextStyle TextNow() const noexcept;
  StyleWhiteSpace WhiteSpaceNow() const noexcept;
  bool InNothing() const noexcept { return hiddenFrom_ != kNone || drawingFrom_ != kNone || HidesText(); }

  // Returns the StyleStack, which has the language tags, and the counts of the
  // styles that it did not apply as written.
  const StyleStack& Styles() const noexcept { return stack_; }
  std::size_t Depth() const noexcept { return stack_.Depth(); }
  std::size_t Levels() const noexcept { return levels_; }

  // Returns the most work that one call does for an element with `attributes`
  // attributes, or for a text of `textBytes` bytes, if `levels` open elements
  // fit in the memory. One unit is a unit of the StyleStack's work, or one read
  // of an attribute, a byte of text, an open element, an open table, or a table
  // column.
  static constexpr std::uint32_t MostWorkFor(std::size_t attributes, std::size_t textBytes,
                                             std::size_t levels) noexcept {
    return static_cast<std::uint32_t>(StyleStack::MostWorkFor(attributes) + (2 * attributes) + textBytes + levels + 1 +
                                      (2 * kMostTableColumns) + kMostOpenTables);
  }
  // Returns the work that the last call did.
  std::uint32_t Work() const noexcept { return work_; }
  // These functions count what the current walk has left out so far.
  //
  // Tables nested deeper than it tracks, and rowspans beyond the columns that
  // it tracks.
  std::uint32_t TablesLeftOut() const noexcept { return tablesLeftOut_; }
  // Reversed lists whose items it numbers up from 1, because it has no count of
  // them (kMostCountedLists).
  std::uint32_t ListsLeftOut() const noexcept { return listsLeftOut_; }
  // Closed drawings that contained visible text, a line end, or a rule, or that
  // showed no picture.
  std::uint32_t DrawingsLeftOut() const noexcept { return drawingsLeftOut_; }
  // Markers of outer items beyond the kMostOuterMarkers of a block.
  std::uint32_t MarkersLeftOut() const noexcept { return markersLeftOut_; }

 private:
  struct Level;
  struct OpenTable {
    std::uint32_t rows = 0;        // The number of rows that have begun.
    std::uint32_t nextColumn = 0;  // The first column after the row's last cell.
    // For each column, one more than the last row that a cell occupies, at most
    // 65535, or 0 if none does.
    std::array<std::uint16_t, kMostTableColumns> heldThrough{};
    // The indexes of the table's element, its open row group, and its open cell
    // among the open elements.
    std::size_t at = 0;
    std::size_t groupAt = static_cast<std::size_t>(-1);
    std::size_t cellAt = static_cast<std::size_t>(-1);
    std::uint16_t number = 0;
    // The open cell.
    std::uint16_t row = 0;
    std::uint16_t column = 0;
    std::uint8_t rowSpan = 1;
    std::uint8_t columnSpan = 1;
    bool header = false;
  };
  void BeginWalk() noexcept;
  // Sets the first number of a list, or the number of an item and the next
  // number of its list.
  void SetNumbers(std::string_view name, const XmlAttributes& attributes, bool list, Level& level) noexcept;
  void OpenTablePart(std::string_view name, const XmlAttributes& attributes, std::size_t index, bool block) noexcept;
  void CloseTablePart(std::size_t index) noexcept;
  void BeginRow(OpenTable& table) noexcept;

  // Return whether the book hides text at the current position, or a picture
  // that is the innermost open element, in a way other than `display: none`.
  bool HidesText() const noexcept { return stack_.Depth() != 0 && !stack_.ShowsText(stack_.Depth() - 1); }
  bool HidesPicture() const noexcept { return stack_.Depth() != 0 && !stack_.ShowsPictures(stack_.Depth() - 1); }

  static std::span<std::uint8_t> ForStyles(std::span<std::uint8_t> memory) noexcept;
  Level Load(std::size_t index) const noexcept;
  void Store(std::size_t index, const Level& level) noexcept;
  // Adds a margin to the margins that meet at the current position.
  void Join(const StyleLength& margin, bool fromBook) noexcept;
  // Calls Settle(), and then adds a padding or a height to the space.
  void Add(const StyleLength& length, bool fromBook) noexcept;
  // Adds the result of the margins that meet to the space. Later margins do not
  // meet them.
  void Settle() noexcept;
  // Begins a block if none is open, and returns whether it began one.
  bool BeginIfNone() noexcept;
  void BeginBlock(bool rule) noexcept;
  void EndBlock(BlockChange& change) noexcept;

  StyleStack stack_;
  std::uint8_t* memory_ = nullptr;  // This class's part of the levels.
  std::size_t levels_ = 0;

  bool open_ = false;
  // The number of open notes, at most kMaxLevels, and that number when the last
  // block began. Close() resets the second when the innermost note around that
  // block closes, so that another note at the same depth is a different note
  // (BlockRecord::noteStart).
  std::uint8_t notes_ = 0;
  std::uint8_t previousNote_ = 0;
  BlockRecord record_;
  // The space above the next block so far: the settled part, and the largest
  // positive and the most negative of the margins that meet now, each with its
  // Measure().
  StyleLength space_;
  bool spaceFromBook_ = false;
  StyleLength above_;
  StyleLength below_;
  std::int32_t aboveMeasure_ = 0;
  std::int32_t belowMeasure_ = 0;
  bool aboveFromBook_ = false;
  bool belowFromBook_ = false;
  bool zeroFromBook_ = false;  // Whether a zero margin among them is the book's.
  bool breakPending_ = false;  // Whether a page ends before the next block.
  // Whether a block has begun in the document. Then, whether an element with
  // `break-after: avoid` that contains the last block has closed, and whether
  // the book set that value for any such element.
  bool anyBegun_ = false;
  bool keepPending_ = false;
  bool keepPendingFromBook_ = false;

  static constexpr std::size_t kNone = static_cast<std::size_t>(-1);
  // The number of open elements, from the outermost, that contain the last
  // block that began.
  std::size_t begun_ = 0;
  // The index of the outermost open element with `break-before: avoid` in which
  // no block has begun.
  std::size_t keepAt_ = kNone;
  // The index of the outermost open element of `display: none`.
  std::size_t hiddenFrom_ = kNone;
  // The index of the outermost open drawing, whether DocumentBlocks left out
  // something visible in it, and whether it shows a picture.
  std::size_t drawingFrom_ = kNone;
  bool drawingDropped_ = false;
  bool drawingPictured_ = false;
  // The number of open elements, from the outermost, that are not empty: a
  // block began inside them, or an element inside them added its height.
  std::size_t filled_ = 0;
  // The index of the element whose first-letter style applies to the next
  // block, and that style.
  std::size_t letterAt_ = kNone;
  TextStyle letter_;
  bool letterFloated_ = false;
  // The index of the floated inline element that opened while no block was
  // open, and whether the open block began inside it.
  std::size_t floatAt_ = kNone;
  bool floatOpen_ = false;
  // A bit for each of the first 64 levels beyond those kept: whether the open
  // element there is a block element.
  std::uint64_t deepBlocks_ = 0;
  std::uint32_t work_ = 0;

  // The open tables that it tracks, the index of the outermost open table that
  // it does not track, and the number of tracked tables that have opened.
  std::array<OpenTable, kMostOpenTables> tables_{};
  std::size_t openTables_ = 0;
  std::size_t untrackedFrom_ = kNone;
  std::uint32_t tablesBegun_ = 0;
  std::uint32_t tablesLeftOut_ = 0;
  std::uint32_t drawingsLeftOut_ = 0;

  // The number of items in each reversed list without a `start`, in the order
  // in which the lists open. Then, how many of these counts the first walk
  // completed, and how many such lists have opened in this walk.
  std::array<std::int32_t, kMostCountedLists> counts_{};
  std::uint32_t counted_ = 0;
  std::uint32_t listsBegun_ = 0;
  std::uint32_t listsLeftOut_ = 0;
  std::uint32_t markersLeftOut_ = 0;
  bool again_ = false;       // Whether this is the second walk.
  bool needsAgain_ = false;  // NeedsAgain().
};

}  // namespace bn::epub
