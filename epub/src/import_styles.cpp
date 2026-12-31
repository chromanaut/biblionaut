#include "import_styles.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <utility>

#include "epub/chapter_import.h"
#include "epub/document_blocks.h"
#include "epub/segment.h"
#include "epub/style_stack.h"
#include "epub/style_values.h"

namespace bn::epub {

BlockStyle BlockStyleOf(const BlockRecord& record, unsigned dropped) noexcept {
  BlockStyle style;
  std::uint32_t has = 0;
  std::uint32_t fromBook = 0;
  const auto field = [&](std::uint16_t bit, bool there, bool book) {
    has |= there ? bit : 0U;
    fromBook |= there && book ? bit : 0U;
  };
  field(kBlockAlign, record.align != StyleAlign::kUnset || record.alignFromBook, record.alignFromBook);
  // An alignment that is not declared, even one recorded as the book's, maps to
  // start, the side that lines start from.
  style.align = AlignNumber(record.align);
  field(kBlockDirection, record.rightToLeft, false);
  style.direction = record.rightToLeft ? 1 : 0;
  field(kBlockSize, record.size != 1000 || record.sizeFromBook, record.sizeFromBook);
  style.size = record.size;
  field(kBlockLineHeight, record.lineHeight.kind != StyleLineHeight::Kind::kUnset || record.lineHeightFromBook,
        record.lineHeightFromBook);
  style.lineMultiple = record.lineHeight.multiple;
  style.lineHeight = record.lineHeight.length;
  field(kBlockIndent, record.hasIndent, record.indentFromBook);
  style.indent = record.indent;
  field(kBlockMarginLeft, !record.marginLeft.IsZero() || record.marginLeftFromBook, record.marginLeftFromBook);
  style.marginLeft = record.marginLeft;
  field(kBlockMarginRight, !record.marginRight.IsZero() || record.marginRightFromBook, record.marginRightFromBook);
  style.marginRight = record.marginRight;
  field(kBlockSpaceBefore, !record.spaceBefore.IsZero() || record.spaceBeforeFromBook, record.spaceBeforeFromBook);
  style.spaceBefore = record.spaceBefore;

  // The breaking bits count as the book's as a whole, so the importer records
  // them as the book's only if none of them is the element's own: a heading
  // kept with what follows, or white space as written.
  std::uint32_t breaking = 0;
  breaking |= record.breakBefore ? kBreakPageBefore : 0U;
  breaking |= record.keepWithPrevious ? kBreakKeepWithPrevious : 0U;
  breaking |= record.keepWithNext ? kBreakKeepWithNext : 0U;
  breaking |= record.keepTogether ? kBreakKeepTogether : 0U;
  breaking |= record.spacesAsWritten ? kBreakSpaceAsWritten : 0U;
  breaking |= record.floated ? kBreakFloated : 0U;
  breaking |= record.note ? kBreakNote : 0U;
  breaking |= record.noteStart ? kBreakNoteStart : 0U;
  breaking |= record.centred ? kBreakCentred : 0U;
  breaking |= std::min(dropped, 3U) << kBreakDroppedShift;
  breaking |= record.kind == BlockKind::kRule && record.ruleLine ? kBreakRuleLine : 0U;
  // A rule's line that the book did not declare is the `hr`'s own.
  const bool ownBit = (record.keepWithNext && !record.keepWithNextFromBook) ||
                      (record.keepWithPrevious && !record.keepWithPreviousFromBook) || record.spacesAsWritten ||
                      (record.kind == BlockKind::kRule && record.ruleLine && !record.ruleLineFromBook);
  field(kBlockBreaking, breaking != 0 || record.keepWithNextFromBook, !ownBit);
  style.breaking = static_cast<std::uint16_t>(breaking);

  field(kBlockDepths, record.quoteDepth != 0 || record.listDepth != 0, false);
  style.quoteDepth = record.quoteDepth;
  style.listDepth = record.listDepth;
  field(kBlockMarker, record.hasMarker, record.markerFromBook);
  style.marker = std::to_underlying(record.marker);
  style.markerNumber = static_cast<std::uint32_t>(record.number);
  style.outerMarkers = record.hasMarker ? record.outerMarkers : std::uint8_t{0};
  for (std::size_t i = 0; i < style.outerMarkers; ++i) {
    const BlockOuterMarker& outer = record.outer[i];
    style.outer[i] = {.marker = std::to_underlying(outer.marker),
                      .number = static_cast<std::uint32_t>(outer.number),
                      .offset = outer.offset};
  }
  field(kBlockWidth, record.centred, true);
  style.width = record.width;
  // Where its cell is, which the document determines and none of the book's
  // sheets do.
  field(kBlockTable, record.inCell, false);
  style.table = record.table;
  style.row = record.row;
  style.column = record.column;
  style.rowSpan = record.rowSpan;
  style.columnSpan = record.columnSpan;
  style.tableBits = record.headerCell ? 1 : 0;
  style.tableDepth = record.tableDepth;
  // How far back its row and its table begin (TableStarts::Fill()).
  field(kBlockTableStart, record.inCell, false);
  style.has = static_cast<std::uint16_t>(has);
  style.fromBook = static_cast<std::uint16_t>(fromBook);
  return style;
}

BlockStyle RestOf(BlockStyle first, bool carriesOn) noexcept {
  BlockStyle style = first;
  constexpr std::uint32_t kFirstOnly = std::uint32_t{kBlockSpaceBefore} | kBlockMarker;
  constexpr std::uint32_t kOwn = std::uint32_t{kBlockIndent} | kBlockBreaking;
  style.has = static_cast<std::uint16_t>((std::uint32_t{style.has} | kOwn) & ~kFirstOnly);
  style.fromBook = static_cast<std::uint16_t>(std::uint32_t{style.fromBook} & ~(kFirstOnly | kOwn));
  style.indent = StyleLength{};
  style.spaceBefore = StyleLength{};
  style.marker = 0;
  style.markerNumber = 0;
  style.outerMarkers = 0;
  style.outer = {};
  std::uint32_t breaking = std::uint32_t{style.breaking} & ~(std::uint32_t{kBreakPageBefore} | kBreakDropped |
                                                             kBreakKeepWithPrevious | kBreakNoteStart);
  if (carriesOn) {
    breaking |= kBreakCarriesOn;
  } else if ((breaking & kBreakKeepTogether) != 0) {
    breaking |= kBreakKeepWithPrevious;  // The block before is part of the same element.
  }
  style.breaking = static_cast<std::uint16_t>(breaking);
  return style;
}

RunStyle RunStyleOf(const TextStyle& text, std::uint16_t blockSize, bool bookLanguage) noexcept {
  RunStyle run;
  run.bits = text.bits;
  // A bit counts as the book's only where it is set. Otherwise, where a sheet
  // states of every paragraph that its text is not bold, each block would begin
  // with a style item that changes nothing.
  run.fromBook = static_cast<std::uint16_t>(text.fromBook & text.bits);
  run.familyClass = std::to_underlying(text.family);
  run.familyFromBook = text.familyFromBook;
  run.familyKey = text.familyKey;
  run.letterSpacing = text.letterSpacing;
  // The StyleStack's number for the language, until the importer writes a style
  // item; and 0 for the book's own language.
  if (text.language != 0) {
    run.language = bookLanguage ? std::uint8_t{0} : text.language;
  }
  // As a fraction of the block's size, to the nearest thousandth.
  if (blockSize != 0) {
    const std::uint32_t of = ((std::uint32_t{text.size} * 1000U) + (blockSize / 2U)) / blockSize;
    run.size = static_cast<std::uint16_t>(std::min<std::uint32_t>(of, 65535));
  }
  return run;
}

void ChapterImporter::TableStarts::Enter(const BlockRecord& record, std::uint32_t number) noexcept {
  // A block in a cell begins a table where the block before is in no cell or in
  // another table. It begins a row there too, or where the block before is in
  // another row.
  if (record.inCell) {
    const bool sameTable = inCell && cellTable == record.outerTable;
    if (!sameTable) {
      tableFirst = number;
      firstRowColumns = 0;
      firstRowOver = false;
    }
    if (!sameTable || cellRow != record.outerRow) {
      rowFirst = number;
      firstRowOver = rowFirst != tableFirst;
    }
    cellTable = record.outerTable;
    cellRow = record.outerRow;
    // The first row's cells in the outermost table: how far across they reach.
    if (!firstRowOver && record.tableDepth == 1) {
      const std::uint32_t reach = std::uint32_t{record.column} + std::max<std::uint32_t>(record.columnSpan, 1);
      firstRowColumns =
          static_cast<std::uint8_t>(std::max<std::uint32_t>(firstRowColumns, std::min<std::uint32_t>(reach, 255)));
    }
  }
  inCell = record.inCell;
}

void ChapterImporter::TableStarts::Fill(BlockStyle& style, std::uint32_t number) const noexcept {
  style.rowStart = static_cast<std::uint16_t>(std::min<std::uint32_t>(number - rowFirst, 65535));
  style.tableStart = static_cast<std::uint16_t>(std::min<std::uint32_t>(number - tableFirst, 65535));
  style.tableColumns = firstRowOver ? firstRowColumns : std::uint8_t{0};
}

}  // namespace bn::epub
