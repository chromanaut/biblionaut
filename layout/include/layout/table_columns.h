#pragma once

#include <array>
#include <cstdint>
#include <span>

#include "epub/segment.h"
#include "layout/block_setting.h"

namespace bn::layout {

// The pager (layout/chapter_pager.h) uses these functions for a table row that
// it lays out side by side. ShareColumns() divides the width of the page's text
// among the columns, and PlaceCell() finds where a block's lines are in its
// cell. docs/chapter-pager.md explains the rules. Widths are in the measure's
// unit, as in BlockMeasures.

// The columns of a row.
struct RowColumns {
  std::uint16_t count = 0;
  // The width of all columns and the gaps between them.
  std::uint16_t width = 0;
  std::uint16_t gap = 0;
  // The width of each column, if `shared` is false.
  std::uint16_t even = 0;
  // Whether the columns have different widths, which `edges` holds.
  bool shared = false;
  // Whether the first column is at the right. ShareColumns() sets this to
  // false, and the pager then sets it from the row's first block.
  bool fromRight = false;
  // The start of each column, and, after the last, its end plus one gap.
  std::array<std::uint32_t, epub::kSegmentTableColumns + 1> edges{};
  // The width that each column's text needs, or BlockMeasures::narrowestColumn
  // if the needs are not known. PlaceCell() reduces a block's margins to leave
  // the text this width.
  std::array<std::uint16_t, epub::kSegmentTableColumns> least{};

  bool operator==(const RowColumns&) const = default;
};

// Divides the width of the page's text (`measures.pageWidth`), less the gaps,
// among `columns` columns, and writes the result to `row`.
//
// `needs` holds the longest word and the longest block of each column, in
// characters, from the chapter's columns page for the table
// (SegmentReader::Columns()). Entries past the row's last column count for the
// last column, and a column without an entry needs nothing. ShareColumns()
// tries these widths in order:
//
//   1. The width of each column's longest block.
//   2. The width of each column's longest word, with room to spare.
//   3. The width of each column's longest word, with little to spare and, if
//      necessary, half the gap. If even these do not fit, the widest columns
//      become narrower, and a word may be too wide for its column.
//
// A column is at least `measures.narrowestColumn` wide in steps 1 and 2, and at
// least half of that in step 3. ShareColumns() also divides the width that is
// left over among the columns. The columns have equal widths if `needs` is
// empty, if the setting gives no characterWidth, or if there are more than
// epub::kSegmentTableColumns columns.
//
// Returns false, and leaves `row` unchanged, if `columns` is 0, if the gaps use
// the whole width, or if equal columns would be narrower than
// `measures.narrowestColumn` and the columns cannot have the widths of steps 1
// and 2.
bool ShareColumns(std::uint32_t columns, const BlockMeasures& measures, std::span<const epub::SegmentColumn> needs,
                  RowColumns& row) noexcept;

// The most characters of a word that count in step 3. A number up to 9,999,999
// fits with its separators. A longer word usually consists of letters, and the
// setter can break it with a hyphen.
inline constexpr std::uint32_t kMostWordCharacters = 9;
// The width of a character in step 3, in eighths of `characterWidth`. A digit
// is a little wider than the average letter.
inline constexpr std::uint32_t kTightCharacterEighths = 9;

// The place of a block's lines in its cell.
struct CellLines {
  // The first column of the cell.
  std::uint16_t column = 0;
  // The left edge of the lines, from the left edge of the page's text.
  std::uint16_t left = 0;
  // The width of the block's first line, and of each later line.
  std::uint16_t firstWidth = 0;
  std::uint16_t restWidth = 0;
};

// The widest margin of a block on a side of its cell that faces another column,
// in gaps.
inline constexpr std::uint32_t kMostMarginBetweenColumns = 2;

// Returns the place of a block's lines in the columns that its cell spans. A
// cell past the row's last column goes in the last column.
//
// `measures` holds the block's margins, which are inside the cell. A block's
// record adds the padding of its cell to the margins around the table, and does
// not separate the two. PlaceCell() therefore limits a margin that faces
// another column to kMostMarginBetweenColumns gaps, so that a margin around the
// table counts only at the two ends of the row. It reduces both margins in
// proportion if they would make the text narrower than its columns need
// (RowColumns::least). The first line keeps its indent only if the indent is
// narrower than the lines.
CellLines PlaceCell(const RowColumns& row, const epub::BlockStyle& style, const BlockMeasures& measures) noexcept;

}  // namespace bn::layout
