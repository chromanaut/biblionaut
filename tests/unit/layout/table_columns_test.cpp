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

TEST(TableColumns, MakesTheColumnsEvenWhereWhatTheirCellsNeedCannotShareThem) {
  const std::array<SegmentColumn, 2> needs = {{{.word = 2, .line = 2}, {.word = 10, .line = 21}}};
  const Cell first{.left = 0, .width = 605};
  const Cell second{.left = 615, .width = 605};
  RowColumns row;
  // A word of 150 characters is wider than the page.
  const std::array<SegmentColumn, 2> tooWide = {{{.word = 150, .line = 150}, {.word = 5, .line = 5}}};
  ASSERT_TRUE(ShareColumns(2, Page(), tooWide, row));
  EXPECT_FALSE(row.shared);
  EXPECT_EQ(CellAt(row, 0), first);
  EXPECT_EQ(CellAt(row, 1), second);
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

TEST(TableColumns, KeepsABlocksMarginsAndIndentInsideItsCellUnlessTheyLeaveItNoRoom) {
  RowColumns row;
  ASSERT_TRUE(ShareColumns(3, Page(), {}, row));
  // Margins of 40 in all, 30 of them on the left, and an indent of 20.
  BlockMeasures margins = Page();
  margins.left = 30;
  margins.restWidth = 1180;
  margins.firstWidth = 1160;
  const CellLines inside = PlaceCell(row, InColumn(1), margins);
  EXPECT_EQ(inside.left, 440U);
  EXPECT_EQ(inside.restWidth, 360U);
  EXPECT_EQ(inside.firstWidth, 340U);
  // Margins of 420 leave a cell of 400 no room, so the lines fill the cell.
  margins.restWidth = 800;
  margins.firstWidth = 780;
  const CellLines filled = PlaceCell(row, InColumn(1), margins);
  EXPECT_EQ(filled.left, 410U);
  EXPECT_EQ(filled.restWidth, 400U);
  EXPECT_EQ(filled.firstWidth, 380U);
}

}  // namespace
