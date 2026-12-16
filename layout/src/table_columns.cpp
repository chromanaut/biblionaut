#include "layout/table_columns.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "epub/segment.h"
#include "layout/block_setting.h"

namespace bn::layout {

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
  RowColumns shared{
      .count = static_cast<std::uint16_t>(columns), .width = measures.pageWidth, .gap = measures.columnGap};
  // By what their cells need, measured as a character's width times their
  // characters.
  if (measures.characterWidth != 0 && columns <= epub::kSegmentTableColumns && !needs.empty()) {
    std::array<std::uint64_t, epub::kSegmentTableColumns> least{};
    std::array<std::uint64_t, epub::kSegmentTableColumns> most{};
    std::uint64_t allLeast = 0;
    std::uint64_t allMost = 0;
    for (std::size_t i = 0; i < columns; ++i) {
      epub::SegmentColumn said = i < needs.size() ? needs[i] : epub::SegmentColumn{};
      for (std::size_t further = columns; i + 1 == columns && further < needs.size(); ++further) {
        said.word = std::max(said.word, needs[further].word);
        said.line = std::max(said.line, needs[further].line);
      }
      least[i] = std::max<std::uint64_t>(narrowest, (std::uint64_t{said.word} * measures.characterWidth * 3) / 2);
      most[i] = std::max<std::uint64_t>(least[i], std::uint64_t{said.line} * measures.characterWidth);
      allLeast += least[i];
      allMost += most[i];
    }
    if (allLeast <= room) {
      const bool atMost = allMost <= room;
      const std::uint64_t over = room - (atMost ? allMost : allLeast);
      const std::uint64_t shares = atMost ? allMost : allMost - allLeast;
      std::uint64_t edge = 0;
      for (std::size_t i = 0; i < columns; ++i) {
        const std::uint64_t share = atMost ? most[i] : most[i] - least[i];
        const std::uint64_t width = (atMost ? most[i] : least[i]) + (over * share / shares);
        shared.edges[i] = static_cast<std::uint32_t>(edge);
        edge += width + measures.columnGap;
      }
      shared.edges[columns] = static_cast<std::uint32_t>(edge);
      shared.shared = true;
      row = shared;
      return true;
    }
  }
  // Evenly.
  const std::uint64_t column = room / columns;
  if (column < narrowest) {
    return false;
  }
  shared.even = static_cast<std::uint16_t>(column);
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
  const std::uint32_t left = row.fromRight ? row.width - from - cell : from;
  const std::uint32_t margins =
      measures.pageWidth > measures.restWidth ? std::uint32_t{measures.pageWidth} - measures.restWidth : 0U;
  const bool inside = margins < cell;
  const std::uint32_t room = inside ? cell - margins : cell;
  const std::uint32_t indent = measures.firstWidth < measures.restWidth ? measures.restWidth - measures.firstWidth : 0U;
  return {.column = static_cast<std::uint16_t>(column),
          .left = static_cast<std::uint16_t>(left + (inside ? std::min<std::uint32_t>(measures.left, margins) : 0U)),
          .firstWidth = static_cast<std::uint16_t>(indent < room ? room - indent : room),
          .restWidth = static_cast<std::uint16_t>(room)};
}

}  // namespace bn::layout
