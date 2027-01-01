#include "epub/document_blocks.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <span>
#include <string_view>

#include "core/text.h"
#include "epub/css_rules.h"
#include "epub/style_stack.h"
#include "epub/xml.h"
#include "names.h"

namespace bn::epub {

namespace {

// The flags of a level. The element owns the first group. An inline element
// inherits the second group from the element it is inside, so these flags are
// those of the nearest enclosing block element. Every element inherits the
// third group from the element it is inside.
constexpr std::uint16_t kBlock = 1U << 0U;              // It begins and ends blocks.
constexpr std::uint16_t kAwaitsItem = 1U << 1U;         // An item of a list in which no block has begun yet.
constexpr std::uint16_t kAwaitsCell = 1U << 2U;         // A table's cell in which no block has begun yet.
constexpr std::uint16_t kHasHeight = 1U << 3U;          // The book gave it a height.
constexpr std::uint16_t kBottomFromBook = 1U << 4U;     // Its bottom margin is the book's.
constexpr std::uint16_t kPadBottomFromBook = 1U << 5U;  // Its bottom padding is the book's.
constexpr std::uint16_t kBreakAfter = 1U << 6U;         // A page ends after it.
constexpr std::uint16_t kCountsDown = 1U << 14U;        // A list whose items count down.
constexpr std::uint16_t kNote = 1U << 15U;              // The element itself marks a note.
constexpr auto kAwaits = static_cast<std::uint16_t>(kAwaitsItem | kAwaitsCell);
constexpr auto kOwn = static_cast<std::uint16_t>(std::uint32_t{kBlock} | kAwaits | kHasHeight | kBottomFromBook |
                                                 kPadBottomFromBook | kBreakAfter | kCountsDown | kNote);

constexpr std::uint16_t kCentred = 1U << 7U;  // A width, and `auto` for both side margins.
constexpr std::uint16_t kKeepWithNext = 1U << 8U;
constexpr std::uint16_t kKeepWithNextFromBook = 1U << 9U;
constexpr auto kOfTheBlock =
    static_cast<std::uint16_t>(std::uint32_t{kCentred} | kKeepWithNext | kKeepWithNextFromBook);

constexpr std::uint16_t kKeepTogether = 1U << 10U;   // It is, or is inside, an element that is kept together.
constexpr std::uint16_t kLeftFromBook = 1U << 11U;   // Some part of what is to its left is the book's.
constexpr std::uint16_t kRightFromBook = 1U << 12U;  // And to its right.
constexpr std::uint16_t kFloated = 1U << 13U;        // It is, or is inside, a block that was floated.

constexpr std::int16_t Sum(std::int32_t a, std::int32_t b) noexcept {
  return static_cast<std::int16_t>(std::clamp<std::int32_t>(a + b, -32768, 32767));
}

// The sum of two lengths, each amount clamped to what 16 bits hold.
constexpr StyleLength Plus(const StyleLength& a, const StyleLength& b) noexcept {
  return {.em = Sum(a.em, b.em), .px = Sum(a.px, b.px), .percent = Sum(a.percent, b.percent)};
}

// The difference of two lengths, each amount clamped the same way.
constexpr StyleLength Minus(const StyleLength& a, const StyleLength& b) noexcept {
  return {.em = Sum(a.em, -std::int32_t{b.em}),
          .px = Sum(a.px, -std::int32_t{b.px}),
          .percent = Sum(a.percent, -std::int32_t{b.percent})};
}

// A length's value at 16 pixels to the em and a page 30 em wide, in 320ths of a
// pixel: for deciding which of two margins is larger, and for nothing else.
constexpr std::int32_t Measure(const StyleLength& length) noexcept {
  return (std::int32_t{length.em} * 80) + (std::int32_t{length.px} * 40) + (std::int32_t{length.percent} * 24);
}

// What CSS leaves at each side of a block element that is `width` wide with
// `auto` for both side margins, beside what is there already (`left` and
// `right`): half of the rest of the page's width. That is nothing where there is
// no rest, and where the width is not a percentage alone: whether anything is
// left beside a width in ems depends on the page.
constexpr StyleLength BesideCentered(const StyleLength& width, const StyleLength& left,
                                     const StyleLength& right) noexcept {
  constexpr StyleLength kPage = {.em = 0, .px = 0, .percent = 6400};
  const StyleLength rest = Minus(Minus(Minus(kPage, width), left), right);
  if (width.em != 0 || width.px != 0 || Measure(rest) <= 0) {
    return {};
  }
  return {.em = static_cast<std::int16_t>(rest.em / 2),
          .px = static_cast<std::int16_t>(rest.px / 2),
          .percent = static_cast<std::int16_t>(rest.percent / 2)};
}

// The level of a heading's name, `h1` to `h6`, or 0 for any other name.
std::uint8_t HeadingLevel(std::string_view name) noexcept {
  if (name.size() != 2 || AsciiLower(name[0]) != 'h' || name[1] < '1' || name[1] > '6') {
    return 0;
  }
  return static_cast<std::uint8_t>(name[1] - '0');
}

// Reads a whole number as an attribute writes one: an optional sign, and one to
// nine digits.
bool Number(std::string_view text, std::int32_t& number) noexcept {
  const bool negative = !text.empty() && text.front() == '-';
  if (!text.empty() && (text.front() == '-' || text.front() == '+')) {
    text.remove_prefix(1);
  }
  if (text.empty() || text.size() > 9) {
    return false;
  }
  std::int32_t value = 0;
  for (const char ch : text) {
    if (ch < '0' || ch > '9') {
      return false;
    }
    value = (value * 10) + (ch - '0');
  }
  number = negative ? -value : value;
  return true;
}

// Whether an attribute marks its element as a note: a prefixed `type`
// (`epub:type`) with the word `footnote`, `endnote` or `rearnote`, or a
// `role` with the word `doc-footnote` or `doc-endnote`.
bool MarksNote(std::string_view name, std::string_view value) noexcept {
  if (IsPrefixedType(name)) {
    return HasWord(value, "footnote") || HasWord(value, "endnote") || HasWord(value, "rearnote");
  }
  return name == "role" && (HasWord(value, "doc-footnote") || HasWord(value, "doc-endnote"));
}

}  // namespace

// What DocumentBlocks keeps of an open element, besides what the StyleStack
// keeps of it.
struct DocumentBlocks::Level {
  // For a list, the number its next item takes; for an item, its own.
  std::int32_t number = 0;
  // To each side, the sum of the margins and the paddings of the element and of
  // every block element it is inside.
  StyleLength left;
  StyleLength right;
  // Its own bottom margin and padding, which wait for it to close; and the
  // height the book gave it, which counts if it closes empty.
  StyleLength marginBottom;
  StyleLength paddingBottom;
  StyleLength height;
  StyleLength width;  // With kCentred.
  std::uint16_t flags = 0;
  // One more than the index of the nearest enclosing block element, and of the
  // nearest enclosing list, counting the element itself if it is one; 0 for
  // none.
  std::uint8_t container = 0;
  std::uint8_t list = 0;
  std::uint8_t heading = 0;  // Its own level, if it is a heading.
  std::uint8_t quotes = 0;   // How many quotations it is inside, itself among them.
  // For a reversed list with no `start` in a first walk, one more than its
  // place among the counts of items; 0 for anything else.
  std::uint16_t counting = 0;
};

const char* BlockKindName(BlockKind kind) noexcept {
  switch (kind) {
    case BlockKind::kParagraph:
      return "paragraph";
    case BlockKind::kHeading:
      return "heading";
    case BlockKind::kListItem:
      return "list-item";
    case BlockKind::kRule:
      return "rule";
    case BlockKind::kTableCell:
      return "table-cell";
  }
  return "?";
}

std::span<std::uint8_t> DocumentBlocks::ForStyles(std::span<std::uint8_t> memory) noexcept {
  if (memory.size() < StyleStack::kLanguagesBytes + kLevelBytes) {
    return {};
  }
  const std::size_t levels = std::min((memory.size() - StyleStack::kLanguagesBytes) / kLevelBytes, kMaxLevels);
  return memory.first(StyleStack::kLanguagesBytes + (levels * StyleStack::kLevelBytes));
}

// Its own levels come after all of the StyleStack's.
DocumentBlocks::DocumentBlocks(std::span<std::uint8_t> memory) noexcept
    : stack_(ForStyles(memory)), memory_(memory.subspan(ForStyles(memory).size()).data()), levels_(stack_.Levels()) {
  static_assert(sizeof(Level) == kOwnLevelBytes, "a level is as large as the header says");
}

void DocumentBlocks::Begin() noexcept {
  counted_ = 0;
  again_ = false;
  BeginWalk();
}

void DocumentBlocks::BeginAgain() noexcept {
  // After a first walk, the counts of the lists that it opened are complete.
  if (!again_) {
    counted_ = std::min<std::uint32_t>(listsBegun_, kMostCountedLists);
  }
  again_ = true;
  BeginWalk();
}

void DocumentBlocks::BeginWalk() noexcept {
  listsBegun_ = 0;
  needsAgain_ = false;
  listsLeftOut_ = 0;
  stack_.Begin();
  open_ = false;
  notes_ = 0;
  previousNote_ = 0;
  record_ = {};
  space_ = {};
  spaceFromBook_ = false;
  above_ = {};
  below_ = {};
  aboveMeasure_ = 0;
  belowMeasure_ = 0;
  aboveFromBook_ = false;
  belowFromBook_ = false;
  zeroFromBook_ = false;
  breakPending_ = false;
  anyBegun_ = false;
  begun_ = 0;
  keepPending_ = false;
  keepPendingFromBook_ = false;
  keepAt_ = kNone;
  hiddenFrom_ = kNone;
  drawingFrom_ = kNone;
  drawingDropped_ = false;
  drawingPictured_ = false;
  filled_ = 0;
  letterAt_ = kNone;
  letterFloated_ = false;
  floatAt_ = kNone;
  floatOpen_ = false;
  deepBlocks_ = 0;
  work_ = 0;
  openTables_ = 0;
  untrackedFrom_ = kNone;
  tablesBegun_ = 0;
  tablesLeftOut_ = 0;
  drawingsLeftOut_ = 0;
  markersLeftOut_ = 0;
}

void DocumentBlocks::BeginRow(OpenTable& table) noexcept {
  table.rows = std::min<std::uint32_t>(table.rows + 1, 65536);
  table.nextColumn = 0;
}

void DocumentBlocks::OpenTablePart(std::string_view name, const XmlAttributes& attributes, std::size_t index,
                                   bool block) noexcept {
  if (untrackedFrom_ != kNone) {
    return;  // Inside a table nested deeper than DocumentBlocks tracks.
  }
  if (SameButForCase(name, "table")) {
    if (openTables_ == kMostOpenTables) {
      untrackedFrom_ = index;
      ++tablesLeftOut_;
      return;
    }
    OpenTable& table = tables_[openTables_++];
    table = OpenTable{};
    table.number = static_cast<std::uint16_t>(std::min<std::uint32_t>(tablesBegun_, 65535));
    tablesBegun_ = std::min<std::uint32_t>(tablesBegun_ + 1, 65536);
    table.at = index;
    return;
  }
  if (openTables_ == 0) {
    return;
  }
  OpenTable& table = tables_[openTables_ - 1];
  if (SameButForCase(name, "thead") || SameButForCase(name, "tbody") || SameButForCase(name, "tfoot")) {
    // The rowspans of the rows before end here.
    table.heldThrough.fill(0);
    work_ += kMostTableColumns;
    table.groupAt = index;
    return;
  }
  if (SameButForCase(name, "tr")) {
    BeginRow(table);
    return;
  }
  const bool header = SameButForCase(name, "th");
  if (!block || !(header || SameButForCase(name, "td")) || table.cellAt != kNone) {
    return;  // Not a cell; or a cell inside a cell of the same table, which is part of the outer cell.
  }
  if (table.rows == 0) {
    BeginRow(table);  // A cell outside any row begins the first row.
  }
  const std::uint32_t row = table.rows - 1;
  // The first column of the row that no cell of a row above holds.
  std::uint32_t column = table.nextColumn;
  while (column < kMostTableColumns && table.heldThrough[column] > row) {
    ++column;
    ++work_;
  }
  const auto spanOf = [&attributes, this](std::string_view wanted) {
    std::int32_t asked = 0;
    std::string_view value;
    ++work_;
    if (!attributes.Find(wanted, value) || !Number(value, asked) || asked < 1) {
      return std::uint8_t{1};
    }
    return static_cast<std::uint8_t>(std::min<std::int32_t>(asked, 255));
  };
  const std::uint8_t rowSpan = spanOf("rowspan");
  const std::uint8_t columnSpan = spanOf("colspan");
  const auto through = static_cast<std::uint16_t>(std::min<std::uint32_t>(row + rowSpan, 65535));
  for (std::uint32_t at = column; at < column + columnSpan && at < kMostTableColumns; ++at) {
    ++work_;
    table.heldThrough[at] = std::max(table.heldThrough[at], through);
  }
  if (rowSpan > 1 && column + columnSpan > kMostTableColumns) {
    ++tablesLeftOut_;  // A rowspan beyond the tracked columns holds nothing below.
  }
  table.nextColumn = std::min<std::uint32_t>(column + columnSpan, 65536);
  table.cellAt = index;
  table.row = static_cast<std::uint16_t>(std::min<std::uint32_t>(row, 65535));
  table.column = static_cast<std::uint16_t>(std::min<std::uint32_t>(column, 65535));
  table.rowSpan = rowSpan;
  table.columnSpan = columnSpan;
  table.header = header;
}

void DocumentBlocks::CloseTablePart(std::size_t index) noexcept {
  if (untrackedFrom_ != kNone) {
    if (index == untrackedFrom_) {
      untrackedFrom_ = kNone;
    }
    return;
  }
  if (openTables_ == 0) {
    return;
  }
  OpenTable& table = tables_[openTables_ - 1];
  if (table.cellAt == index) {
    table.cellAt = kNone;
  } else if (table.groupAt == index) {
    table.heldThrough.fill(0);
    work_ += kMostTableColumns;
    table.groupAt = kNone;
  } else if (table.at == index) {
    --openTables_;
  }
}

DocumentBlocks::Level DocumentBlocks::Load(std::size_t index) const noexcept {
  Level level;
  std::memcpy(&level, memory_ + (index * kOwnLevelBytes), kOwnLevelBytes);
  return level;
}

void DocumentBlocks::Store(std::size_t index, const Level& level) noexcept {
  std::memcpy(memory_ + (index * kOwnLevelBytes), &level, kOwnLevelBytes);
}

void DocumentBlocks::Join(const StyleLength& margin, bool fromBook) noexcept {
  const std::int32_t measure = Measure(margin);
  if (measure == 0) {
    zeroFromBook_ = zeroFromBook_ || fromBook;
  } else if (measure > 0 && measure > aboveMeasure_) {
    above_ = margin;
    aboveMeasure_ = measure;
    aboveFromBook_ = fromBook;
  } else if (measure < 0 && measure < belowMeasure_) {
    below_ = margin;
    belowMeasure_ = measure;
    belowFromBook_ = fromBook;
  }
}

void DocumentBlocks::Settle() noexcept {
  if (aboveMeasure_ == 0 && belowMeasure_ == 0) {
    // Zero margins met here, or none did: the space is the book's if any of
    // them was.
    spaceFromBook_ = spaceFromBook_ || zeroFromBook_;
  }
  if (aboveMeasure_ != 0) {
    space_ = Plus(space_, above_);
    spaceFromBook_ = spaceFromBook_ || aboveFromBook_;
  }
  if (belowMeasure_ != 0) {
    space_ = Plus(space_, below_);
    spaceFromBook_ = spaceFromBook_ || belowFromBook_;
  }
  above_ = {};
  below_ = {};
  aboveMeasure_ = 0;
  belowMeasure_ = 0;
  aboveFromBook_ = false;
  belowFromBook_ = false;
  zeroFromBook_ = false;
}

void DocumentBlocks::Add(const StyleLength& length, bool fromBook) noexcept {
  Settle();
  space_ = Plus(space_, length);
  spaceFromBook_ = spaceFromBook_ || fromBook;
}

void DocumentBlocks::EndBlock(BlockChange& change) noexcept {
  change.ends = true;
  open_ = false;
  floatOpen_ = false;
}

void DocumentBlocks::BeginBlock(bool rule) noexcept {
  const std::size_t depth = stack_.Depth();
  const std::size_t kept = std::min(depth, levels_);
  // Whether the block is kept with the one before it, which `record_` still
  // describes and which is inside the first `begun_` of the open elements.
  // Where that block's own record says that it is kept with the next, this
  // one's does not repeat it.
  const std::size_t shared = std::min(begun_, kept);
  work_ += shared != 0 ? 1U : 0U;
  const bool together = shared != 0 && (Load(shared - 1).flags & kKeepTogether) != 0;
  const bool byBook = together || keepAt_ != kNone || (keepPending_ && keepPendingFromBook_);
  const bool withPrevious = anyBegun_ && !record_.keepWithNext && (byBook || keepPending_);
  record_ = {};
  record_.keepWithPrevious = withPrevious;
  record_.keepWithPreviousFromBook = withPrevious && byBook;
  keepPending_ = false;
  keepPendingFromBook_ = false;
  keepAt_ = kNone;
  anyBegun_ = true;
  begun_ = depth;
  const Level inner = kept == 0 ? Level{} : Load(kept - 1);
  // Its lines follow the nearest enclosing block element.
  ElementStyle lines;
  if (inner.container != 0) {
    stack_.Passes(inner.container - 1U, lines);
  }

  if (rule) {
    record_.kind = BlockKind::kRule;
  } else {
    // Its kind comes from the nearest element that names one. Every item and
    // cell it is inside has now had its first block.
    bool named = false;
    for (std::size_t i = kept; i-- > 0;) {
      ++work_;
      Level level = Load(i);
      if (!named && level.heading != 0) {
        record_.kind = BlockKind::kHeading;
        record_.headingLevel = level.heading;
        named = true;
      }
      if ((level.flags & kAwaitsItem) != 0) {
        if (!named) {
          record_.kind = BlockKind::kListItem;
          named = true;
        }
        ElementStyle item;
        stack_.Passes(i, item);
        // A browser draws an item's marker as part of the item's own text.
        const StyleMarker marker = item.ShowsText() ? item.marker : StyleMarker::kNone;
        if (!record_.hasMarker) {
          record_.hasMarker = true;
          record_.marker = marker;
          record_.markerFromBook = item.markerFromBook || !item.ShowsText();
          record_.number = level.number;
        } else if (marker != StyleMarker::kNone && record_.outerMarkers == kMostOuterMarkers) {
          markersLeftOut_ += markersLeftOut_ != std::numeric_limits<std::uint32_t>::max() ? 1U : 0U;
        } else if (marker != StyleMarker::kNone) {
          // The item's marker stands outside the item's start side, which is
          // as far out from the block's as the block elements between reach.
          BlockOuterMarker& outer = record_.outer[record_.outerMarkers];
          ++record_.outerMarkers;
          outer.marker = marker;
          outer.number = level.number;
          outer.offset = lines.rightToLeft ? Minus(inner.right, level.right) : Minus(inner.left, level.left);
        }
      }
      if ((level.flags & kAwaitsCell) != 0 && !named) {
        record_.kind = BlockKind::kTableCell;
        named = true;
      }
      if ((level.flags & kAwaits) != 0) {
        level.flags = static_cast<std::uint16_t>(level.flags & static_cast<std::uint16_t>(~kAwaits));
        Store(i, level);
      }
    }
  }

  // The cell it is in, from the innermost table that has a cell open; and the
  // row in the outermost such table.
  for (std::size_t i = openTables_; i-- > 0;) {
    ++work_;
    const OpenTable& table = tables_[i];
    if (table.cellAt == kNone) {
      continue;
    }
    if (!record_.inCell) {
      record_.inCell = true;
      record_.table = table.number;
      record_.row = table.row;
      record_.column = table.column;
      record_.rowSpan = table.rowSpan;
      record_.columnSpan = table.columnSpan;
      record_.headerCell = table.header;
      record_.tableDepth = static_cast<std::uint8_t>(i + 1);
    }
    record_.outerTable = table.number;
    record_.outerRow = table.row;
  }

  record_.align = lines.align;
  record_.alignFromBook = lines.alignFromBook;
  record_.rightToLeft = lines.rightToLeft;
  record_.spacesAsWritten = lines.whiteSpace == StyleWhiteSpace::kAsWritten;
  // A size of zero hides the container's own text, and no size can be relative
  // to it: the block has the size of what begins it.
  const TextStyle text = lines.text.size != 0 ? lines.text : TextNow();
  record_.size = text.size;
  record_.sizeFromBook = text.sizeFromBook;
  record_.lineHeight = lines.lineHeight;
  record_.lineHeightFromBook = lines.lineHeightFromBook;
  record_.hasIndent = lines.hasIndent;
  record_.indent = lines.indent;
  record_.indentFromBook = lines.indentFromBook;

  record_.marginLeft = inner.left;
  record_.marginRight = inner.right;
  record_.marginLeftFromBook = (inner.flags & kLeftFromBook) != 0;
  record_.marginRightFromBook = (inner.flags & kRightFromBook) != 0;
  Settle();
  record_.spaceBefore = space_;
  record_.spaceBeforeFromBook = spaceFromBook_;
  space_ = {};
  spaceFromBook_ = false;

  record_.breakBefore = breakPending_;
  breakPending_ = false;
  record_.keepWithNext = (inner.flags & kKeepWithNext) != 0;
  record_.keepWithNextFromBook = (inner.flags & kKeepWithNextFromBook) != 0;
  record_.keepTogether = (inner.flags & kKeepTogether) != 0;
  record_.floated = (inner.flags & kFloated) != 0;
  record_.note = notes_ != 0;
  record_.noteStart = record_.note && previousNote_ != notes_;
  previousNote_ = notes_;
  record_.centred = (inner.flags & kCentred) != 0;
  record_.width = record_.centred ? inner.width : StyleLength{};
  record_.quoteDepth = inner.quotes;
  record_.listDepth = depth == 0 ? std::uint8_t{0} : stack_.Lists(depth - 1);

  if (!rule) {
    if (letterAt_ != kNone) {
      record_.hasFirstLetter = true;
      record_.firstLetter = letter_;
      record_.firstLetterFloated = letterFloated_;
      letterAt_ = kNone;
    }
    if (floatAt_ != kNone) {
      record_.beginsFloated = true;
      floatOpen_ = true;
    }
  }
  filled_ = depth;
  open_ = true;
}

bool DocumentBlocks::BeginIfNone() noexcept {
  if (open_) {
    return false;
  }
  BeginBlock(false);
  return true;
}

// A list numbers its items from its `start`, or from 1, and an `ol` that is
// reversed counts down, from its `start` or from the count of its items. An
// item takes the next number of its list, or the number its own `value` sets.
void DocumentBlocks::SetNumbers(std::string_view name, const XmlAttributes& attributes, bool list,
                                Level& level) noexcept {
  const std::string_view wanted = list ? "start" : "value";
  const bool ordered = list && SameButForCase(name, "ol");
  std::int32_t asked = 0;
  bool has = false;
  bool reversed = false;
  for (std::size_t i = 0; i < attributes.Count(); ++i) {
    if (has && (reversed || !ordered)) {
      break;  // Nothing it reads now can change what it found.
    }
    ++work_;
    const std::string_view attribute = attributes.Name(i);
    has = has || (attribute == wanted && Number(attributes.Value(i), asked));
    reversed = reversed || (ordered && attribute == "reversed");
  }
  constexpr std::int32_t kLeast = std::numeric_limits<std::int32_t>::min();
  constexpr std::int32_t kMost = std::numeric_limits<std::int32_t>::max();

  if (list) {
    level.number = has ? asked : 1;
    if (reversed && !has) {
      // Its first number is the count of its items: the first walk counts
      // them, and the second uses the count.
      const std::uint32_t place = listsBegun_;
      listsBegun_ += listsBegun_ != std::numeric_limits<std::uint32_t>::max() ? 1U : 0U;
      if (again_ && place < counted_) {
        level.number = counts_[place];
      } else if (!again_ && place < kMostCountedLists) {
        needsAgain_ = true;
        counts_[place] = 0;
        level.counting = static_cast<std::uint16_t>(place + 1);
        reversed = false;
      } else {
        listsLeftOut_ += listsLeftOut_ != std::numeric_limits<std::uint32_t>::max() ? 1U : 0U;
        reversed = false;
      }
    }
    level.flags = static_cast<std::uint16_t>(level.flags | (reversed ? kCountsDown : 0U));
    return;
  }

  level.flags = static_cast<std::uint16_t>(level.flags | kAwaitsItem);
  level.number = has ? asked : 1;
  if (level.list == 0) {
    return;
  }
  Level around = Load(level.list - 1U);
  level.number = has ? asked : around.number;
  if ((around.flags & kCountsDown) != 0) {
    around.number = level.number == kLeast ? level.number : level.number - 1;
  } else {
    around.number = level.number == kMost ? level.number : level.number + 1;
  }
  if (around.counting != 0) {
    std::int32_t& count = counts_[around.counting - 1U];
    count += count != kMost ? 1 : 0;
  }
  Store(level.list - 1U, around);
}

BlockChange DocumentBlocks::Open(std::string_view name, const XmlAttributes& attributes, const CssStyle& style,
                                 const CssStyle& firstLetter, ElementStyle& said) noexcept {
  BlockChange change;
  const std::size_t index = stack_.Depth();
  stack_.Open(name, attributes, style, firstLetter, said);
  work_ = stack_.Work();
  if (said.display == StyleDisplay::kNone) {
    if (hiddenFrom_ == kNone) {
      hiddenFrom_ = index;
    }
    return change;
  }
  const bool inDrawing = drawingFrom_ != kNone;
  if (!inDrawing && IsDrawing(name)) {
    drawingFrom_ = index;
    drawingDropped_ = false;
    drawingPictured_ = false;
  }

  // What it inherits from the element it is inside, or from the deepest kept
  // element if that one is not kept.
  const std::size_t outsideKept = std::min(index, levels_);
  Level level = outsideKept == 0 ? Level{} : Load(outsideKept - 1);
  level.flags = static_cast<std::uint16_t>(level.flags & static_cast<std::uint16_t>(~kOwn));
  level.number = 0;
  level.counting = 0;
  level.marginBottom = {};
  level.paddingBottom = {};
  level.height = {};
  level.heading = HeadingLevel(name);
  const bool kept = index < levels_;
  // A note, and everything inside it, is a note's text.
  for (std::size_t i = 0; i < attributes.Count(); ++i) {
    ++work_;
    if (MarksNote(attributes.Name(i), attributes.Value(i))) {
      if (kept) {
        level.flags = static_cast<std::uint16_t>(level.flags | kNote);
        ++notes_;
      }
      break;
    }
  }

  if (SameButForCase(name, "br")) {
    // A line end, whatever display the book sets for a `br`, except in a
    // drawing.
    if (kept) {
      Store(index, level);
    }
    if (inDrawing) {
      drawingDropped_ = drawingDropped_ || !HidesText();
      return change;
    }
    // A hidden `br` still ends the line that it is in. It begins no block, as
    // hidden text begins none.
    change.begins = !HidesText() && BeginIfNone();
    change.lineEnds = open_;
    return change;
  }

  if (SameButForCase(name, "wbr")) {
    // A place where a line of the open block may end, whatever display the
    // book sets for a `wbr`. It begins no block, and in a drawing it is
    // nothing.
    if (kept) {
      Store(index, level);
    }
    change.mayEnd = open_ && !inDrawing && !HidesText();
    return change;
  }

  // An `hr` is a block element, and a rule unless it is in a drawing.
  const bool hr = SameButForCase(name, "hr");
  const bool rule = hr && !inDrawing;
  drawingDropped_ = drawingDropped_ || (hr && inDrawing && !HidesPicture());
  const bool block = said.display != StyleDisplay::kInline || hr;
  OpenTablePart(name, attributes, index, block);
  if (block) {
    change.boundary = true;
    if (open_) {
      EndBlock(change);
    }
    if (said.breakBefore) {
      breakPending_ = true;
    }
    if (said.keepWithPrevious && keepAt_ == kNone) {
      keepAt_ = index;
    }
    Join(said.margin[kStyleTop], (said.marginFromBook & (1U << kStyleTop)) != 0);
    if (!said.padding[kStyleTop].IsZero()) {
      Add(said.padding[kStyleTop], (said.paddingFromBook & (1U << kStyleTop)) != 0);
    }

    level.container = static_cast<std::uint8_t>(index + 1);
    std::uint32_t fromBook = std::uint32_t{said.marginFromBook} | said.paddingFromBook;
    if ((level.flags & kCentred) != 0 && openTables_ == 0) {
      // The block element around it is centered, so what is inside that
      // element stands in its column. A table and what is inside it do not,
      // because the pager takes a block's margins out of each cell.
      const StyleLength beside = BesideCentered(level.width, level.left, level.right);
      level.left = Plus(level.left, beside);
      level.right = Plus(level.right, beside);
      fromBook |= beside.IsZero() ? 0U : (1U << kStyleLeft) | (1U << kStyleRight);
    }
    level.left = Plus(Plus(level.left, said.margin[kStyleLeft]), said.padding[kStyleLeft]);
    level.right = Plus(Plus(level.right, said.margin[kStyleRight]), said.padding[kStyleRight]);
    // From here on, these flags are its own, not those of the block around it.
    std::uint32_t flags = (std::uint32_t{level.flags} & ~std::uint32_t{kOfTheBlock}) | kBlock;
    flags |= (fromBook & (1U << kStyleLeft)) != 0 ? kLeftFromBook : 0U;
    flags |= (fromBook & (1U << kStyleRight)) != 0 ? kRightFromBook : 0U;
    level.marginBottom = said.margin[kStyleBottom];
    level.paddingBottom = said.padding[kStyleBottom];
    flags |= (said.marginFromBook & (1U << kStyleBottom)) != 0 ? kBottomFromBook : 0U;
    flags |= (said.paddingFromBook & (1U << kStyleBottom)) != 0 ? kPadBottomFromBook : 0U;
    if (said.hasHeight && said.height.percent == 0) {
      // A percentage is of the height of what the element is in, which has none
      // of its own on a page of text, so CSS computes it as `auto`.
      flags |= kHasHeight;
      level.height = said.height;
    }
    level.width = {};
    if (said.hasWidth && said.marginLeftAuto && said.marginRightAuto) {
      flags |= kCentred;
      level.width = said.width;
    }
    flags |= said.keepWithNext ? kKeepWithNext : 0U;
    flags |= said.keepWithNextFromBook ? kKeepWithNextFromBook : 0U;
    flags |= said.keepTogether ? kKeepTogether : 0U;
    flags |= said.floated != StyleFloat::kNone ? kFloated : 0U;
    flags |= said.breakAfter ? kBreakAfter : 0U;
    flags |= SameButForCase(name, "td") || SameButForCase(name, "th") ? kAwaitsCell : 0U;
    level.flags = static_cast<std::uint16_t>(flags);
    if (SameButForCase(name, "blockquote") && level.quotes != 255) {
      ++level.quotes;
    }
    if (said.hasFirstLetter) {
      letterAt_ = index;
      letter_ = said.firstLetter;
      letterFloated_ = said.firstLetterFloated;
    }
  } else if (said.floated != StyleFloat::kNone && !open_ && floatAt_ == kNone) {
    floatAt_ = index;
  }

  if (kept) {
    const bool list = stack_.Lists(index) != (index == 0 ? 0 : stack_.Lists(index - 1));
    if (list) {
      level.list = static_cast<std::uint8_t>(index + 1);
    }
    if (list || said.display == StyleDisplay::kListItem) {
      SetNumbers(name, attributes, list, level);
    }
    Store(index, level);
  } else if (block && index - levels_ < 64) {
    deepBlocks_ |= std::uint64_t{1} << (index - levels_);
  }

  if (rule) {
    BeginBlock(true);
    constexpr auto kTopAndBottom = static_cast<std::uint8_t>((1U << kStyleTop) | (1U << kStyleBottom));
    record_.ruleLine = (said.borders & kTopAndBottom) != 0;
    record_.ruleLineFromBook = (said.bordersFromBook & kTopAndBottom) != 0;
    change.begins = true;
  }
  return change;
}

BlockChange DocumentBlocks::Close() noexcept {
  BlockChange change;
  work_ = 0;
  const std::size_t depth = stack_.Depth();
  if (depth == 0) {
    return change;
  }
  const std::size_t index = depth - 1;
  if (hiddenFrom_ != kNone) {
    stack_.Close();
    if (index == hiddenFrom_) {
      hiddenFrom_ = kNone;
    }
    return change;
  }
  if (index == drawingFrom_) {
    if (drawingDropped_ || (!drawingPictured_ && stack_.ShowsPictures(index))) {
      drawingsLeftOut_ += drawingsLeftOut_ != std::numeric_limits<std::uint32_t>::max() ? 1U : 0U;
    }
    drawingFrom_ = kNone;
  }

  if (index < levels_) {
    const Level level = Load(index);
    if ((level.flags & kBlock) != 0) {
      change.boundary = true;
      // A block open where an item that awaits its first block closes is the
      // rule that the item itself is: such an item is not empty.
      const bool rule = open_;
      if (open_) {
        EndBlock(change);
      }
      if ((level.flags & kAwaitsItem) != 0 && !rule && drawingFrom_ == kNone) {
        // An item with nothing in it: a block of one empty line, which shows
        // the item's marker unless that is none or the item is hidden.
        ElementStyle item;
        stack_.Passes(index, item);
        if (item.marker != StyleMarker::kNone && item.ShowsText()) {
          BeginBlock(false);
          open_ = false;
          floatOpen_ = false;
          change.empty = true;
        }
      }
      if (index >= filled_ && (level.flags & kHasHeight) != 0) {
        // It is empty, and the book gave it a height: a space.
        Add(level.height, true);
        filled_ = index;
      }
      if (!level.paddingBottom.IsZero()) {
        Add(level.paddingBottom, (level.flags & kPadBottomFromBook) != 0);
      }
      Join(level.marginBottom, (level.flags & kBottomFromBook) != 0);
      if ((level.flags & kBreakAfter) != 0) {
        breakPending_ = true;
      }
      if ((level.flags & kKeepWithNext) != 0 && index < begun_) {
        // Its last block, whichever element that is in, is kept with what
        // follows the element.
        keepPending_ = true;
        keepPendingFromBook_ = keepPendingFromBook_ || (level.flags & kKeepWithNextFromBook) != 0;
      }
    }
    if ((level.flags & kNote) != 0) {
      if (previousNote_ == notes_) {
        previousNote_ = 0;
      }
      --notes_;
    }
  } else if (index - levels_ < 64 && ((deepBlocks_ >> (index - levels_)) & 1U) != 0) {
    deepBlocks_ &= ~(std::uint64_t{1} << (index - levels_));
    change.boundary = true;
    if (open_) {
      EndBlock(change);
    }
  }

  // An empty list item can itself be a cell. Its marker still belongs
  // in that cell when all of the item's text was hidden.
  CloseTablePart(index);
  if (floatAt_ == index) {
    change.floatEnds = floatOpen_;
    floatAt_ = kNone;
    floatOpen_ = false;
  }
  if (letterAt_ == index) {
    letterAt_ = kNone;
  }
  if (keepAt_ == index) {
    keepAt_ = kNone;
  }
  stack_.Close();
  filled_ = std::min(filled_, index);
  begun_ = std::min(begun_, index);
  return change;
}

BlockChange DocumentBlocks::Text(std::string_view text) noexcept {
  BlockChange change;
  work_ = 0;
  if (hiddenFrom_ != kNone || HidesText()) {
    return change;
  }
  bool blank = true;
  for (std::size_t i = 0; i < text.size() && blank; ++i) {
    ++work_;
    blank = core::IsAsciiSpace(text[i]);
  }
  if (drawingFrom_ != kNone) {
    // A drawing's text is part of the drawing, which nothing draws.
    drawingDropped_ = drawingDropped_ || !blank;
    return change;
  }
  if (blank) {
    // White space begins no block; inside a block it is part of the block.
    change.shown = open_;
    return change;
  }
  change.begins = BeginIfNone();
  change.shown = true;
  return change;
}

bool IsPicture(std::string_view name) noexcept {
  const std::string_view unprefixed = XmlLocalName(name);
  return SameButForCase(name, "img") || SameButForCase(unprefixed, "image");
}

bool IsDrawing(std::string_view name) noexcept {
  const std::string_view unprefixed = XmlLocalName(name);
  return SameButForCase(unprefixed, "svg");
}

BlockChange DocumentBlocks::Picture() noexcept {
  BlockChange change;
  work_ = 0;
  if (hiddenFrom_ == kNone && !HidesPicture()) {
    change.begins = BeginIfNone();
    change.shown = true;
    drawingPictured_ = drawingPictured_ || drawingFrom_ != kNone;
  }
  return change;
}

StyleWhiteSpace DocumentBlocks::WhiteSpaceNow() const noexcept {
  ElementStyle said;
  if (stack_.Depth() != 0) {
    stack_.Passes(stack_.Depth() - 1, said);
  }
  return said.whiteSpace;
}

TextStyle DocumentBlocks::TextNow() const noexcept {
  ElementStyle said;
  if (stack_.Depth() != 0) {
    stack_.Passes(stack_.Depth() - 1, said);
  }
  return said.text;
}

}  // namespace bn::epub
