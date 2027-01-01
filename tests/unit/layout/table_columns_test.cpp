#include "layout/table_columns.h"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <span>

#include "epub/segment.h"
#include "layout/block_setting.h"

namespace {

using bn::epub::BlockStyle;
using bn::epub::SegmentColumn;
using bn::layout::BlockMeasures;
using bn::layout::CellLines;
using bn::layout::PlaceCell;
using bn::layout::RowColumns;
using bn::layout::ShareColumns;

// Returns the measures of a block without margins. The page's text is 1220
// wide, the gap between columns is 10, and a character is 10 wide.
BlockMeasures Page() {
  BlockMeasures page;
  page.firstWidth = 1220;
  page.restWidth = 1220;
  page.columnGap = 10;
  page.narrowestColumn = 100;
  page.pageWidth = 1220;
  page.characterWidth = 10;
  return page;
}

BlockStyle InColumn(std::uint16_t column, std::uint8_t span = 1) {
  BlockStyle style;
  style.column = column;
  style.columnSpan = span;
  return style;
}

// The left edge of a cell's lines, and their width.
struct Cell {
  std::uint16_t left = 0;
  std::uint16_t width = 0;

  bool operator==(const Cell&) const = default;
};

Cell CellAt(const RowColumns& row, std::uint16_t column, std::uint8_t span = 1) {
  const CellLines lines = PlaceCell(row, InColumn(column, span), Page());
  return {.left = lines.left, .width = lines.restWidth};
}

TEST(TableColumns, SharesWhatIsLeftOverInProportionToTheWidestWhereEveryColumnFitsAtItsWidest) {
  // The first column's longest block has only 2 characters, so the column gets
  // the least width, 100. The second column needs 210 for its block of 21
  // characters. The columns share the other 900 in proportion to these widths.
  const std::array<SegmentColumn, 2> needs = {{{.word = 2, .line = 2}, {.word = 10, .line = 21}}};
  RowColumns row;
  ASSERT_TRUE(ShareColumns(2, Page(), needs, row));
  EXPECT_TRUE(row.shared);
  EXPECT_EQ(CellAt(row, 0), (Cell{.left = 0, .width = 390}));
  EXPECT_EQ(CellAt(row, 1), (Cell{.left = 400, .width = 819}));
}

TEST(TableColumns, GivesEachColumnItsNarrowestAndSharesTheRestByHowMuchWiderItsWidestIs) {
  // The first column needs 180 for its word of 12 characters, and can use no
  // more. The second column needs at least 100 and can use 2400, so it gets all
  // of the remaining width.
  const std::array<SegmentColumn, 2> needs = {{{.word = 12, .line = 12}, {.word = 5, .line = 240}}};
  RowColumns row;
  ASSERT_TRUE(ShareColumns(2, Page(), needs, row));
  EXPECT_EQ(CellAt(row, 0), (Cell{.left = 0, .width = 180}));
  EXPECT_EQ(CellAt(row, 1), (Cell{.left = 190, .width = 1030}));
}

TEST(TableColumns, CountsWhatTheColumnsPageHoldsPastTheLastColumnForTheLastAndNothingForAColumnItLacks) {
  // The entry for a third column counts for the second, which is the last.
  const std::array<SegmentColumn, 3> more = {
      {{.word = 2, .line = 2}, {.word = 3, .line = 3}, {.word = 10, .line = 21}}};
  RowColumns row;
  ASSERT_TRUE(ShareColumns(2, Page(), more, row));
  EXPECT_EQ(CellAt(row, 1), (Cell{.left = 400, .width = 819}));
  // Only the first column has an entry, so the second has the least width plus
  // its part of the remaining width.
  const std::array<SegmentColumn, 1> fewer = {{{.word = 10, .line = 21}}};
  ASSERT_TRUE(ShareColumns(2, Page(), fewer, row));
  EXPECT_EQ(CellAt(row, 0), (Cell{.left = 0, .width = 819}));
  EXPECT_EQ(CellAt(row, 1), (Cell{.left = 829, .width = 390}));
}

TEST(TableColumns, SharesByWhatTheLongestWordsNeedWhereTheNarrowestWidthsDoNotFit) {
  // The widths of step 2, 900 + 100 + 600 + 100, are more than the 1190 that
  // the page has. In step 3, at most nine characters of a word count, each an
  // eighth wider than the setting's: 101 for nine, and 67 for six. These widths
  // add up to 336. The columns share the other 854 in proportion to the
  // difference between their two widths: 799, 33, 499, and 33.
  const std::array<SegmentColumn, 4> needs = {
      {{.word = 60, .line = 60}, {.word = 6, .line = 6}, {.word = 40, .line = 90}, {.word = 6, .line = 6}}};
  RowColumns row;
  ASSERT_TRUE(ShareColumns(4, Page(), needs, row));
  EXPECT_TRUE(row.shared);
  EXPECT_EQ(row.gap, 10U);
  EXPECT_EQ(CellAt(row, 0), (Cell{.left = 0, .width = 101 + 500}));
  EXPECT_EQ(CellAt(row, 1), (Cell{.left = 611, .width = 67 + 20}));
  EXPECT_EQ(CellAt(row, 2), (Cell{.left = 708, .width = 101 + 312}));
  EXPECT_EQ(CellAt(row, 3), (Cell{.left = 1131, .width = 67 + 20}));
}

// Returns the measures for a page whose text is 660 wide, with a gap of 20.
BlockMeasures NarrowPage() {
  BlockMeasures page = Page();
  page.pageWidth = 660;
  page.firstWidth = 660;
  page.restWidth = 660;
  page.columnGap = 20;
  return page;
}

TEST(TableColumns, HalvesTheGapWhereTheLongestWordsDoNotFitOtherwise) {
  // Six words of nine characters need 606. The page has 560 for six columns
  // with gaps of 20, and 610 with gaps of 10.
  BlockMeasures page = NarrowPage();
  page.narrowestColumn = 90;
  std::array<SegmentColumn, 6> needs{};
  needs.fill({.word = 9, .line = 9});
  RowColumns row;
  ASSERT_TRUE(ShareColumns(6, page, needs, row));
  EXPECT_TRUE(row.shared);
  EXPECT_EQ(row.gap, 10U);
  // Each column has 101. The remaining 4 are too few to divide among six
  // columns.
  for (std::uint16_t i = 0; i < 6; ++i) {
    EXPECT_EQ(CellAt(row, i), (Cell{.left = static_cast<std::uint16_t>(i * 111), .width = 101})) << i;
  }
  // Six words of eight characters need 540, which fits with the whole gap.
  needs.fill({.word = 8, .line = 8});
  ASSERT_TRUE(ShareColumns(6, page, needs, row));
  EXPECT_EQ(row.gap, 20U);
  EXPECT_EQ(CellAt(row, 1).left, 90U + 3U + 20U);
}

TEST(TableColumns, NarrowsTheWidestColumnsWhereNotEvenTheLongestWordsFit) {
  // With characters 14 wide, a word of nine characters needs 141, one of six
  // needs 94, and one of four needs 63. The column with a word of two gets half
  // the least width of a column, 45. The sum is 625, but the page has only 610
  // with gaps of 10, so the three widest columns shrink to 136.
  BlockMeasures page = NarrowPage();
  page.narrowestColumn = 90;
  page.characterWidth = 14;
  std::array<SegmentColumn, 6> needs = {{{.word = 9, .line = 9},
                                         {.word = 2, .line = 2},
                                         {.word = 20, .line = 20},
                                         {.word = 6, .line = 6},
                                         {.word = 9, .line = 9},
                                         {.word = 4, .line = 4}}};
  RowColumns row;
  ASSERT_TRUE(ShareColumns(6, page, needs, row));
  EXPECT_TRUE(row.shared);
  EXPECT_EQ(row.gap, 10U);
  const auto widths = [&row] {
    std::array<std::uint16_t, 6> all{};
    for (std::uint16_t i = 0; i < 6; ++i) {
      all.at(i) = CellAt(row, i).width;
    }
    return all;
  };
  EXPECT_EQ(widths(), (std::array<std::uint16_t, 6>{136, 45, 136, 94, 136, 63}));
  // The last column ends at the edge of the page's text.
  EXPECT_EQ(row.edges[6] - row.gap, 660U);
  // With characters 18 wide, the columns need 1031. If only the five widest
  // shrank, they would be narrower than the sixth, so all six are equal.
  needs[1] = {.word = 9, .line = 9};
  needs[5] = {.word = 9, .line = 9};
  page.characterWidth = 18;
  ASSERT_TRUE(ShareColumns(6, page, needs, row));
  EXPECT_EQ(widths(), (std::array<std::uint16_t, 6>{101, 101, 101, 101, 101, 101}));
}

TEST(TableColumns, MakesTheColumnsEvenWhereNothingSaysWhatTheirCellsNeed) {
  const std::array<SegmentColumn, 2> needs = {{{.word = 2, .line = 2}, {.word = 10, .line = 21}}};
  const Cell second{.left = 615, .width = 605};
  RowColumns row;
  // The table has no columns page.
  ASSERT_TRUE(ShareColumns(2, Page(), {}, row));
  EXPECT_FALSE(row.shared);
  EXPECT_EQ(CellAt(row, 1), second);
  // The setting gives no width of a character.
  BlockMeasures noCharacters = Page();
  noCharacters.characterWidth = 0;
  ASSERT_TRUE(ShareColumns(2, noCharacters, needs, row));
  EXPECT_FALSE(row.shared);
  EXPECT_EQ(CellAt(row, 1), second);
  // The row has more columns than a columns page can hold.
  BlockMeasures narrow = Page();
  narrow.narrowestColumn = 10;
  constexpr std::uint32_t kMany = bn::epub::kSegmentTableColumns + 1;
  ASSERT_TRUE(ShareColumns(kMany, narrow, needs, row));
  EXPECT_FALSE(row.shared);
  EXPECT_EQ(row.even, (1220U - (10U * (kMany - 1))) / kMany);
}

TEST(TableColumns, RefusesColumnsThatWouldBeTooNarrowAndLeavesTheRowAsItWas) {
  RowColumns row;
  ASSERT_TRUE(ShareColumns(2, Page(), {}, row));
  row.fromRight = true;
  const RowColumns was = row;
  EXPECT_FALSE(ShareColumns(0, Page(), {}, row));
  EXPECT_TRUE(row == was);
  // The gaps between 123 columns use the whole width.
  EXPECT_FALSE(ShareColumns(123, Page(), {}, row));
  EXPECT_TRUE(row == was);
  // Three even columns of 400 are narrower than 500.
  BlockMeasures wide = Page();
  wide.narrowestColumn = 500;
  EXPECT_FALSE(ShareColumns(3, wide, {}, row));
  EXPECT_TRUE(row == was);
  // ShareColumns() also returns false if the needs are known, even though the
  // words need far less than the least width of a column.
  const std::array<SegmentColumn, 3> needs = {{{.word = 2, .line = 2}, {.word = 2, .line = 2}, {.word = 2, .line = 2}}};
  EXPECT_FALSE(ShareColumns(3, wide, needs, row));
  EXPECT_TRUE(row == was);
}

TEST(TableColumns, PlacesTheCellsOfARightToLeftRowFromTheRight) {
  RowColumns row;
  ASSERT_TRUE(ShareColumns(3, Page(), {}, row));
  row.fromRight = true;
  EXPECT_EQ(CellAt(row, 0), (Cell{.left = 820, .width = 400}));
  EXPECT_EQ(CellAt(row, 1), (Cell{.left = 410, .width = 400}));
  EXPECT_EQ(CellAt(row, 2), (Cell{.left = 0, .width = 400}));
}

TEST(TableColumns, PutsACellFurtherOverThanTheLastColumnInTheLastAndKeepsASpanWithinTheRow) {
  RowColumns row;
  ASSERT_TRUE(ShareColumns(3, Page(), {}, row));
  EXPECT_EQ(PlaceCell(row, InColumn(5), Page()).column, 2U);
  EXPECT_EQ(CellAt(row, 5), (Cell{.left = 820, .width = 400}));
  // The cell spans five columns, and the row has only two from there on.
  EXPECT_EQ(CellAt(row, 1, 5), (Cell{.left = 410, .width = 810}));
  // A span of 0 is a span of 1.
  EXPECT_EQ(CellAt(row, 1, 0), (Cell{.left = 410, .width = 400}));
}

// Returns the measures of a block with these margins on Page().
BlockMeasures WithMargins(std::uint16_t left, std::uint16_t right) {
  BlockMeasures block = Page();
  block.left = left;
  block.restWidth = static_cast<std::uint16_t>(block.pageWidth - left - right);
  block.firstWidth = block.restWidth;
  return block;
}

Cell Placed(const RowColumns& row, std::uint16_t column, const BlockMeasures& block, std::uint8_t span = 1) {
  const CellLines lines = PlaceCell(row, InColumn(column, span), block);
  return {.left = lines.left, .width = lines.restWidth};
}

TEST(TableColumns, KeepsABlocksMarginsAndIndentInsideItsCell) {
  RowColumns row;
  ASSERT_TRUE(ShareColumns(3, Page(), {}, row));
  // Margins of 15 on the left and 10 on the right, and an indent of 20.
  BlockMeasures block = WithMargins(15, 10);
  block.firstWidth = static_cast<std::uint16_t>(block.restWidth - 20);
  const CellLines lines = PlaceCell(row, InColumn(1), block);
  EXPECT_EQ(lines.left, 425U);
  EXPECT_EQ(lines.restWidth, 375U);
  EXPECT_EQ(lines.firstWidth, 355U);
}

TEST(TableColumns, LeavesAColumnsLongestWordItsWidthWhateverTheMarginsOfItsCells) {
  // The first column has exactly the 180 that its word of 12 characters needs,
  // so its cells have no room for margins. The second has room to spare.
  const std::array<SegmentColumn, 2> needs = {{{.word = 12, .line = 12}, {.word = 5, .line = 240}}};
  RowColumns row;
  ASSERT_TRUE(ShareColumns(2, Page(), needs, row));
  const BlockMeasures padded = WithMargins(20, 20);
  EXPECT_EQ(Placed(row, 0, padded), (Cell{.left = 0, .width = 180}));
  EXPECT_EQ(Placed(row, 1, padded), (Cell{.left = 210, .width = 990}));
  // Margins as wide as the column, or wider, give the same result.
  EXPECT_EQ(Placed(row, 0, WithMargins(179, 0)), (Cell{.left = 0, .width = 180}));
  EXPECT_EQ(Placed(row, 0, WithMargins(180, 0)), (Cell{.left = 0, .width = 180}));
  EXPECT_EQ(Placed(row, 0, WithMargins(300, 300)), (Cell{.left = 0, .width = 180}));
}

TEST(TableColumns, SharesWhatAColumnHasBeyondItsLeastBetweenMarginsThatNeedMore) {
  // The columns are 605 wide, and the first needs 505.
  RowColumns row;
  ASSERT_TRUE(ShareColumns(2, Page(), {}, row));
  row.least[0] = 505;
  // Margins of 90 and 10 fill the 100 that is left.
  EXPECT_EQ(Placed(row, 0, WithMargins(90, 10)), (Cell{.left = 90, .width = 505}));
  // Margins of 180 and 20 need twice as much, and shrink to half.
  EXPECT_EQ(Placed(row, 0, WithMargins(180, 20)), (Cell{.left = 90, .width = 505}));
}

TEST(TableColumns, GivesTheTextTheWholeCellWhereColumnsAreNarrowerThanTheirWords) {
  // The words need 900 each, and the page has 1210 for both. Each column
  // therefore gets 605, and its blocks get no margins.
  const std::array<SegmentColumn, 2> needs = {{{.word = 60, .line = 60}, {.word = 60, .line = 60}}};
  RowColumns row;
  ASSERT_TRUE(ShareColumns(2, Page(), needs, row));
  EXPECT_EQ(Placed(row, 0, WithMargins(20, 20)), (Cell{.left = 0, .width = 605}));
  EXPECT_EQ(Placed(row, 1, WithMargins(20, 20)), (Cell{.left = 615, .width = 605}));
}

TEST(TableColumns, CountsAMarginAroundTheTableOnceForTheRow) {
  // Every cell's block has the margins of the quotation around the table, 100
  // on each side. They count in full at the two ends of the row, and as two
  // gaps, 20, on a side that faces another column.
  RowColumns row;
  ASSERT_TRUE(ShareColumns(3, Page(), {}, row));
  const BlockMeasures quoted = WithMargins(100, 100);
  EXPECT_EQ(Placed(row, 0, quoted), (Cell{.left = 100, .width = 280}));
  EXPECT_EQ(Placed(row, 1, quoted), (Cell{.left = 430, .width = 360}));
  EXPECT_EQ(Placed(row, 2, quoted), (Cell{.left = 840, .width = 280}));
  // The first cell spans two columns, and the second cell spans all three.
  EXPECT_EQ(Placed(row, 0, quoted, 2), (Cell{.left = 100, .width = 690}));
  EXPECT_EQ(Placed(row, 0, quoted, 3), (Cell{.left = 100, .width = 1020}));
}

TEST(TableColumns, CountsTheMarginsOfARightToLeftRowAtItsOwnEnds) {
  RowColumns row;
  ASSERT_TRUE(ShareColumns(3, Page(), {}, row));
  row.fromRight = true;
  const BlockMeasures quoted = WithMargins(100, 60);
  EXPECT_EQ(Placed(row, 0, quoted), (Cell{.left = 840, .width = 320}));
  EXPECT_EQ(Placed(row, 1, quoted), (Cell{.left = 430, .width = 360}));
  EXPECT_EQ(Placed(row, 2, quoted), (Cell{.left = 100, .width = 280}));
}

TEST(TableColumns, LeavesACellThatSpansColumnsWhatAllOfThemNeed) {
  // The columns are 400 wide, and each needs 390. A cell that spans two
  // therefore has 20 for margins, and a cell that spans all three has 30.
  RowColumns row;
  ASSERT_TRUE(ShareColumns(3, Page(), {}, row));
  row.least.fill(390);
  const BlockMeasures quoted = WithMargins(100, 100);
  EXPECT_EQ(Placed(row, 1, quoted), (Cell{.left = 415, .width = 390}));
  EXPECT_EQ(Placed(row, 0, quoted, 3), (Cell{.left = 15, .width = 1190}));
}

}  // namespace
