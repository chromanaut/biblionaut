#pragma once

#include <array>
#include <cstdint>
#include <span>

#include "epub/segment.h"
#include "layout/block_setting.h"

namespace bn::layout {

// How the chapter pager (layout/chapter_pager.h) shares the width of a page's
// text among the columns of a table's row that it lays out side by side, and
// where a block's lines go in its cell (docs/chapter-pager.md). Widths are in
// the measure's unit, as in BlockMeasures.

// The columns of a row: how many there are, how wide all of them are with the
// gaps between them, the gap, and whether they go from the right, as the row's
// first block decides; and how wide one column is where they are even, or,
// where they are not (`shared`), where each one begins and where the last
// ends, with a gap after it. ShareColumns() leaves `fromRight` false.
struct RowColumns {
  std::uint16_t count = 0;
  std::uint16_t width = 0;
  std::uint16_t gap = 0;
  std::uint16_t even = 0;
  bool shared = false;
  bool fromRight = false;
  std::array<std::uint32_t, epub::kSegmentTableColumns + 1> edges{};

  bool operator==(const RowColumns&) const = default;
};

// Shares the page's text width (`measures.pageWidth`) among `columns` columns,
// less the gap between each two (`measures.columnGap`), into `row`.
//
// Where `needs` holds what the chapter's columns page records for the row's
// table, and the setting gives the width of a character, the columns share the
// width by what their cells need. Each column is at least as wide as its
// longest word, and as `measures.narrowestColumn`, and at most as wide as its
// longest block. A word counts as half as wide again as its characters, for
// the capitals and wide letters it may have, which even out over a line. A
// column past those that `needs` holds needs nothing, and what it holds for
// columns past the row's last counts for the last column. Where every column
// fits at its widest, they share the width left over in proportion to their
// widest. Otherwise each column has its narrowest, and they share the width
// left over in proportion to how much wider each one's widest is.
//
// The columns are even where they have more columns than a columns page
// holds, where their narrowest widths do not fit, or where there are no needs
// or no width of a character. Returns false, and leaves `row` unchanged, where
// there are no columns, where the gaps take the whole width, or where even
// columns would be narrower than the narrowest a column may be.
bool ShareColumns(std::uint32_t columns, const BlockMeasures& measures, std::span<const epub::SegmentColumn> needs,
                  RowColumns& row) noexcept;

// Where a block's lines go in its cell: the cell's column, where its lines
// begin from the left of the page's text, and how wide its first line and the
// lines after it may be.
struct CellLines {
  std::uint16_t column = 0;
  std::uint16_t left = 0;
  std::uint16_t firstWidth = 0;
  std::uint16_t restWidth = 0;
};

// Where the lines of a block whose style is `style` go in the row's columns:
// in the columns that its cell spans, of which a cell further over than the
// last column has only the last. The block's own margins (`measures`), which
// include its cell's padding, are inside its cell, unless they leave the cell
// no room. Its first line stays as much narrower than the rest as it was.
CellLines PlaceCell(const RowColumns& row, const epub::BlockStyle& style, const BlockMeasures& measures) noexcept;

}  // namespace bn::layout
