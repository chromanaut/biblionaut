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

// A page whose text is 1220 wide, with a gap of 10 between two columns, none
// narrower than 100, and characters 10 wide; a block with no margins.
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

// Where the cell in `column` begins and how wide its lines are.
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
  // The first column needs 100 at most: its longest block, of 2 characters, is
  // narrower than the narrowest column. The second needs 210, its longest block
  // of 21 characters. The 900 left over goes in proportion to those.
  const std::array<SegmentColumn, 2> needs = {{{.word = 2, .line = 2}, {.word = 10, .line = 21}}};
  RowColumns row;
  ASSERT_TRUE(ShareColumns(2, Page(), needs, row));
  EXPECT_TRUE(row.shared);
  EXPECT_EQ(CellAt(row, 0), (Cell{.left = 0, .width = 390}));
  EXPECT_EQ(CellAt(row, 1), (Cell{.left = 400, .width = 819}));
}

TEST(TableColumns, GivesEachColumnItsNarrowestAndSharesTheRestByHowMuchWiderItsWidestIs) {
  // A word of 12 characters counts as 180 wide, which the first column needs
  // at least and at most. The second column needs at least the narrowest, 100,
  // and far more than there is room for at most, so it takes all that is left.
  const std::array<SegmentColumn, 2> needs = {{{.word = 12, .line = 12}, {.word = 5, .line = 240}}};
  RowColumns row;
  ASSERT_TRUE(ShareColumns(2, Page(), needs, row));
  EXPECT_EQ(CellAt(row, 0), (Cell{.left = 0, .width = 180}));
  EXPECT_EQ(CellAt(row, 1), (Cell{.left = 190, .width = 1030}));
}

TEST(TableColumns, CountsWhatTheColumnsPageHoldsPastTheLastColumnForTheLastAndNothingForAColumnItLacks) {
  // What the page holds for a third column counts for the second, the last.
  const std::array<SegmentColumn, 3> more = {
      {{.word = 2, .line = 2}, {.word = 3, .line = 3}, {.word = 10, .line = 21}}};
  RowColumns row;
  ASSERT_TRUE(ShareColumns(2, Page(), more, row));
  EXPECT_EQ(CellAt(row, 1), (Cell{.left = 400, .width = 819}));
  // A page that holds only the first column: the second needs nothing, and is
  // at its narrowest before it shares what is left over.
  const std::array<SegmentColumn, 1> fewer = {{{.word = 10, .line = 21}}};
  ASSERT_TRUE(ShareColumns(2, Page(), fewer, row));
  EXPECT_EQ(CellAt(row, 0), (Cell{.left = 0, .width = 819}));
  EXPECT_EQ(CellAt(row, 1), (Cell{.left = 829, .width = 390}));
}

TEST(TableColumns, SharesByWhatTheLongestWordsNeedWhereTheNarrowestWidthsDoNotFit) {
  // Words of 60 characters and 6 have narrowest widths of 900 and 100, and
  // words of 40 and 6 have 600 and 100: with four columns, 2200 for a page that
  // has 1190. Nine characters of a word count, each an eighth wider than the
  // setting's, 101, and six need 67. Those come to 336, and the 854 left over
  // goes by how much wider the narrowest widths are: 799, 33, 499 and 33.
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

// A page whose text is 660 wide, for columns that need nearly all of it.
BlockMeasures NarrowPage() {
  BlockMeasures page = Page();
  page.pageWidth = 660;
  page.firstWidth = 660;
  page.restWidth = 660;
  page.columnGap = 20;
  return page;
}

TEST(TableColumns, HalvesTheGapWhereTheLongestWordsDoNotFitOtherwise) {
  // Six words of nine characters need 606. With gaps of 20 the page has 560
  // for six columns, and with gaps of 10 it has 610.
  BlockMeasures page = NarrowPage();
  page.narrowestColumn = 90;
  std::array<SegmentColumn, 6> needs{};
  needs.fill({.word = 9, .line = 9});
  RowColumns row;
  ASSERT_TRUE(ShareColumns(6, page, needs, row));
  EXPECT_TRUE(row.shared);
  EXPECT_EQ(row.gap, 10U);
  // Each has 101, and none of the 4 left over, which six cannot share.
  for (std::uint16_t i = 0; i < 6; ++i) {
    EXPECT_EQ(CellAt(row, i), (Cell{.left = static_cast<std::uint16_t>(i * 111), .width = 101})) << i;
  }
  // With words of eight characters, which need 540, the gap is whole.
  needs.fill({.word = 8, .line = 8});
  ASSERT_TRUE(ShareColumns(6, page, needs, row));
  EXPECT_EQ(row.gap, 20U);
  EXPECT_EQ(CellAt(row, 1).left, 90U + 3U + 20U);
}

TEST(TableColumns, NarrowsTheWidestColumnsWhereNotEvenTheLongestWordsFit) {
  // With characters 14 wide, a word of nine needs 141, one of six 94 and one of
  // four 63, and one of two has half the narrowest, 45. Three of nine and one of
  // each other come to 625. With gaps of 10 the page has 610, so the three have
  // 136 each, and the others what they need.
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
  // The columns end where the page does.
  EXPECT_EQ(row.edges[6] - row.gap, 660U);
  // With characters 18 wide, five words of nine characters and one of six come
  // to 1031. The five would have less than the one needs, so all six are equal.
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
  // No columns page for the table.
  ASSERT_TRUE(ShareColumns(2, Page(), {}, row));
  EXPECT_FALSE(row.shared);
  EXPECT_EQ(CellAt(row, 1), second);
  // No width of a character from the setting.
  BlockMeasures noCharacters = Page();
  noCharacters.characterWidth = 0;
  ASSERT_TRUE(ShareColumns(2, noCharacters, needs, row));
  EXPECT_FALSE(row.shared);
  EXPECT_EQ(CellAt(row, 1), second);
  // More columns than a columns page has room for.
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
  // 123 columns have gaps that take the whole width.
  EXPECT_FALSE(ShareColumns(123, Page(), {}, row));
  EXPECT_TRUE(row == was);
  // Three even columns of 400 are narrower than 500.
  BlockMeasures wide = Page();
  wide.narrowestColumn = 500;
  EXPECT_FALSE(ShareColumns(3, wide, {}, row));
  EXPECT_TRUE(row == was);
  // The same where the cells' needs are known and the narrowest widths do not
  // fit, though the words need far less.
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
  // Two columns and the gap between them, of the five that the cell spans.
  EXPECT_EQ(CellAt(row, 1, 5), (Cell{.left = 410, .width = 810}));
  // A span of 0 is a span of 1.
  EXPECT_EQ(CellAt(row, 1, 0), (Cell{.left = 410, .width = 400}));
}

// A block on Page() with these margins.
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
  // The first column has the 180 that its word of 12 characters needs, and no
  // more, so its cells have no room for margins. The second has far more than
  // it needs, so its cells have theirs.
  const std::array<SegmentColumn, 2> needs = {{{.word = 12, .line = 12}, {.word = 5, .line = 240}}};
  RowColumns row;
  ASSERT_TRUE(ShareColumns(2, Page(), needs, row));
  const BlockMeasures padded = WithMargins(20, 20);
  EXPECT_EQ(Placed(row, 0, padded), (Cell{.left = 0, .width = 180}));
  EXPECT_EQ(Placed(row, 1, padded), (Cell{.left = 210, .width = 990}));
  // Margins as wide as the column, and wider, do the same.
  EXPECT_EQ(Placed(row, 0, WithMargins(179, 0)), (Cell{.left = 0, .width = 180}));
  EXPECT_EQ(Placed(row, 0, WithMargins(180, 0)), (Cell{.left = 0, .width = 180}));
  EXPECT_EQ(Placed(row, 0, WithMargins(300, 300)), (Cell{.left = 0, .width = 180}));
}

TEST(TableColumns, SharesWhatAColumnHasBeyondItsLeastBetweenMarginsThatNeedMore) {
  // Even columns of 605, of which the first needs 505.
  RowColumns row;
  ASSERT_TRUE(ShareColumns(2, Page(), {}, row));
  row.least[0] = 505;
  // 90 on the left, and 10 on the right, take all of the 100 there are.
  EXPECT_EQ(Placed(row, 0, WithMargins(90, 10)), (Cell{.left = 90, .width = 505}));
  // 180 and 20 are twice as much.
  EXPECT_EQ(Placed(row, 0, WithMargins(180, 20)), (Cell{.left = 90, .width = 505}));
}

TEST(TableColumns, GivesTheTextTheWholeCellWhereColumnsAreNarrowerThanTheirWords) {
  // Words of 60 characters need 900 each, and the page has 1210 for both, so
  // each has half of that, and margins take nothing more from them.
  const std::array<SegmentColumn, 2> needs = {{{.word = 60, .line = 60}, {.word = 60, .line = 60}}};
  RowColumns row;
  ASSERT_TRUE(ShareColumns(2, Page(), needs, row));
  EXPECT_EQ(Placed(row, 0, WithMargins(20, 20)), (Cell{.left = 0, .width = 605}));
  EXPECT_EQ(Placed(row, 1, WithMargins(20, 20)), (Cell{.left = 615, .width = 605}));
}

TEST(TableColumns, CountsAMarginAroundTheTableOnceForTheRow) {
  // Every cell's block has the margins of the quotation around the table, 100
  // on each side. The row begins 100 in and ends 100 in, and between two
  // columns there are two gaps' worth of margin on each side of the gap.
  RowColumns row;
  ASSERT_TRUE(ShareColumns(3, Page(), {}, row));
  const BlockMeasures quoted = WithMargins(100, 100);
  EXPECT_EQ(Placed(row, 0, quoted), (Cell{.left = 100, .width = 280}));
  EXPECT_EQ(Placed(row, 1, quoted), (Cell{.left = 430, .width = 360}));
  EXPECT_EQ(Placed(row, 2, quoted), (Cell{.left = 840, .width = 280}));
  // A cell that spans columns ends where they do.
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
  // Columns of 400 with 10 between them, of which each needs 390: two of them
  // and their gap have 20 for margins, and all three have 30.
  RowColumns row;
  ASSERT_TRUE(ShareColumns(3, Page(), {}, row));
  row.least.fill(390);
  const BlockMeasures quoted = WithMargins(100, 100);
  EXPECT_EQ(Placed(row, 1, quoted), (Cell{.left = 415, .width = 390}));
  EXPECT_EQ(Placed(row, 0, quoted, 3), (Cell{.left = 15, .width = 1190}));
}

}  // namespace
