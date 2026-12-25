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
// ends, with a gap after it. `least` is each column's narrowest width, as
// ShareColumns() works it out, or the narrowest a column may be where the
// column's needs are not known; a block's margins never take room in its cell
// that the text needs to be that wide. ShareColumns() leaves `fromRight` false.
struct RowColumns {
  std::uint16_t count = 0;
  std::uint16_t width = 0;
  std::uint16_t gap = 0;
  std::uint16_t even = 0;
  bool shared = false;
  bool fromRight = false;
  std::array<std::uint32_t, epub::kSegmentTableColumns + 1> edges{};
  std::array<std::uint16_t, epub::kSegmentTableColumns> least{};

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
// Where the narrowest widths do not fit, the columns are as wide as their
// longest words need with little to spare. Of a word, kMostWordCharacters
// count, each a little wider than the setting's character
// (kTightCharacterEighths), and a column may be half as wide as the narrowest
// otherwise. Where these widths do not fit either, the gap between columns is
// half as wide. Where they then fit, the columns share the width left over in
// proportion to how much wider each one's narrowest is. Where they still do
// not, the widest columns are narrower, all of them equally wide, and the
// others keep the width that their words need: a short word or number has no
// place to be broken, and a long word usually has. A word can be too wide for
// its column here, and the pager lays out in order each row that has such a
// word (layout/chapter_pager.h).
//
// The columns are even where the row has more columns than a columns page
// holds, or where there are no needs or no width of a character. Returns false,
// and leaves `row` unchanged, where there are no columns, where the gaps take
// the whole width, or, where the narrowest widths do not fit or are not known,
// where even columns would be narrower than the narrowest a column may be.
bool ShareColumns(std::uint32_t columns, const BlockMeasures& measures, std::span<const epub::SegmentColumn> needs,
                  RowColumns& row) noexcept;

// How many characters of a column's longest word count where the columns'
// narrowest widths do not fit. Nine hold a number up to 9,999,999 with its
// separators. A longer word is nearly always one of letters, which can be
// broken with a hyphen.
inline constexpr std::uint32_t kMostWordCharacters = 9;
// How wide each of those characters counts, in eighths of the setting's
// character: a figure is a little wider than the average letter.
inline constexpr std::uint32_t kTightCharacterEighths = 9;

// Where a block's lines go in its cell: the cell's column, where its lines
// begin from the left of the page's text, and how wide its first line and the
// lines after it may be.
struct CellLines {
  std::uint16_t column = 0;
  std::uint16_t left = 0;
  std::uint16_t firstWidth = 0;
  std::uint16_t restWidth = 0;
};

// The most of a block's margin that counts on a side of its cell where another
// column of the row is, as a multiple of the gap between columns.
inline constexpr std::uint32_t kMostMarginBetweenColumns = 2;

// Where the lines of a block whose style is `style` go in the row's columns:
// in the columns that its cell spans, of which a cell further over than the
// last column has only the last. The block's own margins (`measures`) are
// inside its cell. They are the sum of its cell's padding and of every margin
// around the table, and the record does not show how much each contributes. So
// that a row has the margins around the table once, and not once for each of
// its cells, the margin on a side where another column is counts for at most
// kMostMarginBetweenColumns gaps. The margins then share what the cell's
// columns have beyond their least widths (`row.least`), in proportion, where
// they would take more than that. The block's first line stays as much narrower
// than the rest as it was.
CellLines PlaceCell(const RowColumns& row, const epub::BlockStyle& style, const BlockMeasures& measures) noexcept;

}  // namespace bn::layout
