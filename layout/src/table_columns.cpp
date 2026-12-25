#include "layout/table_columns.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "epub/segment.h"
#include "layout/block_setting.h"

namespace bn::layout {

namespace {

// A width for each column that a columns page has room for.
using Widths = std::array<std::uint64_t, epub::kSegmentTableColumns>;

// Sets where each of the row's columns begins: each is as wide as `base`
// has it, plus its part of `over`, which the columns share in proportion to
// `shares`.
void SetEdges(const Widths& base, const Widths& shares, std::uint64_t over, RowColumns& row) noexcept {
  const std::size_t columns = row.count;
  std::uint64_t all = 0;
  for (std::size_t i = 0; i < columns; ++i) {
    all += shares[i];
  }
  all = std::max<std::uint64_t>(all, 1);
  std::uint64_t edge = 0;
  for (std::size_t i = 0; i < columns; ++i) {
    row.edges[i] = static_cast<std::uint32_t>(edge);
    edge += base[i] + (over * shares[i] / all) + row.gap;
  }
  row.edges[columns] = static_cast<std::uint32_t>(edge);
  row.shared = true;
}

// How wide the widest of `columns` columns may be, so that they fit in `room`
// where each has its width in `widths` or, if that is more, this one. The
// widths themselves come to more than the room.
std::uint64_t WidestThatFits(const Widths& widths, std::size_t columns, std::uint64_t room) noexcept {
  std::uint64_t widest = 0;
  // Each round shares what the columns narrower than `widest` leave among the
  // others. That never makes `widest` less, so there is at most a round for
  // each column and one more.
  for (std::size_t round = 0; round <= columns; ++round) {
    std::uint64_t left = room;
    std::uint64_t others = 0;
    for (std::size_t i = 0; i < columns; ++i) {
      if (widths[i] <= widest) {
        left -= widths[i];
      } else {
        ++others;
      }
    }
    widest = others == 0 ? widest : left / others;
  }
  return widest;
}

}  // namespace

bool ShareColumns(std::uint32_t columns, const BlockMeasures& measures, std::span<const epub::SegmentColumn> needs,
                  RowColumns& row) noexcept {
  if (columns == 0) {
    return false;
  }
  // The columns share the page's text width, less the gaps between them, and
  // must not be too narrow.
  const std::uint64_t gaps = std::uint64_t{measures.columnGap} * (columns - 1U);
  if (gaps >= measures.pageWidth) {
    return false;
  }
  const std::uint64_t room = measures.pageWidth - gaps;
  const std::uint64_t narrowest = std::max<std::uint16_t>(measures.narrowestColumn, 1);
  const std::uint64_t even = room / columns;
  RowColumns shared{
      .count = static_cast<std::uint16_t>(columns), .width = measures.pageWidth, .gap = measures.columnGap};
  shared.least.fill(static_cast<std::uint16_t>(narrowest));
  if (measures.characterWidth == 0 || columns > epub::kSegmentTableColumns || needs.empty()) {
    if (even < narrowest) {
      return false;
    }
    shared.even = static_cast<std::uint16_t>(even);
    row = shared;
    return true;
  }

  // By what their cells need, measured as a character's width times their
  // characters: each column's narrowest width, how much wider its widest is,
  // and the width that its longest word needs with little to spare.
  const std::uint64_t floor = narrowest / 2;
  Widths least{};
  Widths most{};
  Widths wider{};
  Widths word{};
  std::uint64_t allLeast = 0;
  std::uint64_t allMost = 0;
  std::uint64_t allWords = 0;
  for (std::size_t i = 0; i < columns; ++i) {
    epub::SegmentColumn said = i < needs.size() ? needs[i] : epub::SegmentColumn{};
    for (std::size_t further = columns; i + 1 == columns && further < needs.size(); ++further) {
      said.word = std::max(said.word, needs[further].word);
      said.line = std::max(said.line, needs[further].line);
    }
    const std::uint64_t counted = std::min<std::uint64_t>(said.word, kMostWordCharacters);
    least[i] = std::max<std::uint64_t>(narrowest, (std::uint64_t{said.word} * measures.characterWidth * 3) / 2);
    most[i] = std::max<std::uint64_t>(least[i], std::uint64_t{said.line} * measures.characterWidth);
    wider[i] = most[i] - least[i];
    word[i] = std::max<std::uint64_t>(floor, counted * measures.characterWidth * kTightCharacterEighths / 8);
    shared.least[i] = static_cast<std::uint16_t>(std::min<std::uint64_t>(least[i], 65535));
    allLeast += least[i];
    allMost += most[i];
    allWords += word[i];
  }
  if (allMost <= room) {
    SetEdges(most, most, room - allMost, shared);
    row = shared;
    return true;
  }
  if (allLeast <= room) {
    SetEdges(least, wider, room - allLeast, shared);
    row = shared;
    return true;
  }
  if (even < narrowest) {
    return false;
  }
  // Narrower than that, and with half the gap where they still do not fit.
  std::uint64_t tight = room;
  if (allWords > room) {
    shared.gap = static_cast<std::uint16_t>(measures.columnGap / 2);
    tight = measures.pageWidth - (std::uint64_t{shared.gap} * (columns - 1U));
  }
  if (allWords <= tight) {
    Widths shares{};
    for (std::size_t i = 0; i < columns; ++i) {
      shares[i] = std::max(least[i], word[i]) - word[i];
    }
    SetEdges(word, shares, tight - allWords, shared);
  } else {
    const std::uint64_t widest = WidestThatFits(word, columns, tight);
    for (std::uint64_t& width : word) {
      width = std::min(width, widest);
    }
    SetEdges(word, {}, 0, shared);
  }
  row = shared;
  return true;
}

CellLines PlaceCell(const RowColumns& row, const epub::BlockStyle& style, const BlockMeasures& measures) noexcept {
  const std::uint32_t columns = std::max<std::uint32_t>(row.count, 1);
  const std::uint32_t column = std::min<std::uint32_t>(style.column, columns - 1U);
  const std::uint32_t span = std::min<std::uint32_t>(style.columnSpan == 0 ? 1U : style.columnSpan, columns - column);
  const std::uint32_t cell =
      row.shared ? row.edges[column + span] - row.edges[column] - row.gap : (span * row.even) + ((span - 1) * row.gap);
  const std::uint32_t from = row.shared ? row.edges[column] : column * (std::uint32_t{row.even} + row.gap);
  const std::uint32_t cellLeft = row.fromRight ? row.width - from - cell : from;
  // The block's margins, of which a side where another column is has only so
  // much.
  const std::uint32_t both =
      measures.pageWidth > measures.restWidth ? std::uint32_t{measures.pageWidth} - measures.restWidth : 0U;
  const std::uint32_t between = kMostMarginBetweenColumns * row.gap;
  const bool first = column == 0;
  const bool last = column + span == columns;
  std::uint32_t left = std::min<std::uint32_t>(measures.left, both);
  std::uint32_t right = both - left;
  if (!(row.fromRight ? last : first)) {
    left = std::min(left, between);
  }
  if (!(row.fromRight ? first : last)) {
    right = std::min(right, between);
  }
  // They leave the text what its columns need at least. A row with more columns
  // than `least` has room for has the same least width for all of them.
  std::uint32_t least = (span - 1) * row.gap;
  for (std::uint32_t i = column; i < column + span; ++i) {
    least += row.least[std::min<std::size_t>(i, row.least.size() - 1)];
  }
  const std::uint32_t spare = cell > least ? cell - least : 0U;
  if (left + right > spare) {
    left = (left * spare) / (left + right);
    right = spare - left;
  }
  const std::uint32_t room = cell - left - right;
  const std::uint32_t indent = measures.firstWidth < measures.restWidth ? measures.restWidth - measures.firstWidth : 0U;
  return {.column = static_cast<std::uint16_t>(column),
          .left = static_cast<std::uint16_t>(cellLeft + left),
          .firstWidth = static_cast<std::uint16_t>(indent < room ? room - indent : room),
          .restWidth = static_cast<std::uint16_t>(room)};
}

}  // namespace bn::layout
