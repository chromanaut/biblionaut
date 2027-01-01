#include "draw/kerning_table.h"

#include <algorithm>
#include <array>

#include "core/checksum.h"
#include "core/endian.h"

namespace bn::draw {
namespace {

using Bytes = std::span<const std::uint8_t>;
constexpr std::size_t kMember = 4;  // A glyph and its class.
constexpr std::size_t kPair = 6;    // A column and a signed adjustment.

bool MembersGood(Bytes members, std::size_t groups) noexcept {
  for (std::size_t at = 0; at < members.size(); at += kMember) {
    if (core::LoadLe16(members, at + 2) >= groups ||
        (at != 0 && core::LoadLe16(members, at) <= core::LoadLe16(members, at - kMember))) {
      return false;
    }
  }
  return true;
}

// Returns the offset of the entry for a glyph in a list of members, or for a
// column in a row, or the list's length if it has none.
std::size_t Find(Bytes list, std::size_t stride, std::uint32_t key) noexcept {
  std::size_t low = 0;
  std::size_t high = list.size() / stride;
  while (low < high) {
    const auto mid = low + (high - low) / 2;
    const auto value = core::LoadLe16(list, mid * stride);
    if (value == key) {
      return mid * stride;
    }
    if (value < key) {
      low = mid + 1;
    } else {
      high = mid;
    }
  }
  return list.size();
}

// Maps a row or a column of the index (`group`) to a row or a column of the
// matrix that Prepare() builds (`place`).
struct Line {
  std::uint16_t group = 0;
  std::uint8_t place = 0;
};

// Returns the rows or the columns of the index that `selected` uses, without
// duplicates and sorted by `group`. Writes the place of each glyph to `places`:
// 0 if the index has no row or column for it. Otherwise, places count from 1 in
// order of first use.
std::span<const Line> Collect(Bytes members, std::span<const std::uint32_t> selected, std::span<std::uint8_t> places,
                              std::span<Line> lines) noexcept {
  std::uint8_t count = 0;
  places[0] = 0;
  for (std::size_t i = 1; i < selected.size(); ++i) {
    const auto at = Find(members, kMember, selected[i]);
    if (at == members.size()) {
      places[i] = 0;
      continue;
    }
    const auto group = core::LoadLe16(members, at + 2);
    const auto known = lines.first(count);
    const auto line = std::ranges::lower_bound(known, group, {}, &Line::group);
    if (line == known.end() || line->group != group) {
      std::ranges::copy_backward(line, known.end(), lines.first(count + std::size_t{1}).end());
      *line = {.group = group, .place = ++count};
    }
    places[i] = line->place;
  }
  return lines.first(count);
}

// Numbers the distinct rows or columns of the matrix in order of first
// appearance, and returns the highest number. Row 0 and column 0 are all zeros,
// so every row or column of zeros gets number 0.
std::uint8_t Number(std::span<std::uint8_t> numbers, const auto& same) noexcept {
  std::uint8_t count = 0;
  numbers[0] = 0;
  for (std::size_t i = 1; i < numbers.size(); ++i) {
    std::size_t j = 0;
    while (j < i && !same(i, j)) {
      ++j;
    }
    numbers[i] = j == i ? ++count : numbers[j];
  }
  return count;
}

}  // namespace

std::uint32_t KerningTable::GlyphChecksum(std::span<const std::uint32_t> glyphs) noexcept {
  std::uint32_t sum = 0;
  std::array<std::uint8_t, 4> bytes{};
  for (const auto glyph : glyphs) {
    core::StoreLe32(bytes, glyph);
    sum = core::Crc32(bytes, sum);
  }
  return sum;
}

bool KerningTable::Open(Bytes bytes, std::uint32_t font, std::span<const std::uint32_t> glyphs) noexcept {
  return OpenWithChecksum(bytes, font, GlyphChecksum(glyphs));
}

bool KerningTable::OpenWithChecksum(Bytes bytes, std::uint32_t font, std::uint32_t glyphChecksum) noexcept {
  *this = {};
  if (bytes.size() < kHeaderBytes + 4 || core::LoadLe32(bytes, 0) != kMagic || core::LoadLe32(bytes, 4) != font ||
      core::LoadLe32(bytes, 8) != glyphChecksum ||
      core::LoadLe32(bytes, bytes.size() - 4) != core::Crc32(bytes.first(bytes.size() - 4))) {
    return false;
  }
  const std::size_t firstBytes = core::LoadLe16(bytes, 12) * kMember;
  const std::size_t secondBytes = core::LoadLe16(bytes, 14) * kMember;
  const std::size_t rows = core::LoadLe16(bytes, 16);
  const std::size_t columns = core::LoadLe16(bytes, 18);
  const auto units = core::LoadLe32(bytes, 20);
  const auto startBytes = (rows + 1) * 4;
  const auto body = bytes.subspan(kHeaderBytes, bytes.size() - kHeaderBytes - 4);
  if (units == 0 || body.size() < firstBytes + secondBytes + startBytes) {
    return false;
  }
  const auto firsts = body.first(firstBytes);
  const auto seconds = body.subspan(firstBytes, secondBytes);
  const auto starts = body.subspan(firstBytes + secondBytes, startBytes);
  const auto pairs = body.subspan(firstBytes + secondBytes + startBytes);
  if (!MembersGood(firsts, rows) || !MembersGood(seconds, columns) || core::LoadLe32(starts, 0) != 0 ||
      pairs.size() % kPair != 0 || core::LoadLe32(starts, rows * 4) != pairs.size() / kPair) {
    return false;
  }
  std::size_t begin = 0;
  for (std::size_t row = 0; row < rows; ++row) {
    const std::size_t end = core::LoadLe32(starts, (row + 1) * 4);
    if (end <= begin || end > pairs.size() / kPair) {
      return false;
    }
    for (auto i = begin; i < end; ++i) {
      const auto column = core::LoadLe16(pairs, i * kPair);
      if (column >= columns || (i > begin && column <= core::LoadLe16(pairs, (i - 1) * kPair))) {
        return false;
      }
    }
    begin = end;
  }
  sizes_ = bytes.subspan(kSizesAt, kHeaderBytes - kSizesAt);
  firsts_ = firsts;
  seconds_ = seconds;
  starts_ = starts;
  pairs_ = pairs;
  units_ = units;
  return true;
}

bool KerningTable::Prepare(std::span<const std::uint32_t> selected, std::uint16_t size, std::span<std::uint8_t> work,
                           Classes& result) const noexcept {
  result = {};
  const auto n = selected.size();
  const auto needed = WorkBytes(n);
  if (!IsOpen() || size == 0 || size > kLargestSize || needed == 0 || work.size() < needed || selected[0] != 0) {
    return false;
  }
  const auto first = work.first(n);
  const auto second = work.subspan(n, n);
  // The size mask covers the entire face. If it has no bit for this size, no
  // glyph kerns.
  const auto bit = size - 1U;
  const bool kerns = (sizes_[bit / 8] & (1U << (bit % 8))) != 0;
  // Build a matrix with one row and one column for each class of the index that
  // the selection uses. Many glyphs share a class, so this takes less work than
  // a row and a column for each glyph. Row 0 and column 0 stay zero, for glyphs
  // that do not kern.
  std::array<Line, kMostGlyphs> rowLines{};
  std::array<Line, kMostGlyphs> columnLines{};
  const auto rows = Collect(kerns ? firsts_ : Bytes{}, selected, first, rowLines);
  const auto columns = Collect(kerns ? seconds_ : Bytes{}, selected, second, columnLines);
  const auto width = columns.size() + 1;
  const auto matrix = work.subspan(n * 2, (rows.size() + 1) * width);
  std::ranges::fill(matrix, std::uint8_t{0});
  for (const auto& row : rows) {
    const std::size_t begin = core::LoadLe32(starts_, row.group * std::size_t{4});
    const std::size_t end = core::LoadLe32(starts_, (row.group + std::size_t{1}) * 4);
    // The row's pairs and `columns` are both in column order, so one pass over
    // the pairs finds every adjustment.
    auto pairs = pairs_.subspan(begin * kPair, (end - begin) * kPair);
    for (const auto& column : columns) {
      while (!pairs.empty() && core::LoadLe16(pairs, 0) < column.group) {
        pairs = pairs.subspan(kPair);
      }
      if (!pairs.empty() && core::LoadLe16(pairs, 0) == column.group) {
        const std::int64_t amount = static_cast<std::int32_t>(core::LoadLe32(pairs, 2));
        const auto rounded = ((amount < 0 ? -amount : amount) * 8 * size + units_) / (2 * std::int64_t{units_});
        matrix[row.place * width + column.place] =
            static_cast<std::uint8_t>(std::clamp<std::int64_t>(amount < 0 ? -rounded : rounded, -128, 127));
      }
    }
  }
  // Merge classes that differ in the font but have the same adjustments for
  // these glyphs at this size.
  std::array<std::uint8_t, kMostGlyphs> rowNumbers{};
  std::array<std::uint8_t, kMostGlyphs> columnNumbers{};
  result.firsts = Number(std::span(rowNumbers).first(rows.size() + 1), [&](std::size_t a, std::size_t b) {
    return std::ranges::equal(matrix.subspan(a * width, width), matrix.subspan(b * width, width));
  });
  result.seconds = Number(std::span(columnNumbers).first(width), [&](std::size_t a, std::size_t b) {
    for (std::size_t row = 0; row < matrix.size(); row += width) {
      if (matrix[row + a] != matrix[row + b]) {
        return false;
      }
    }
    return true;
  });
  // Compact the matrix in place, and keep only the first row and the first
  // column of each class. The write position never passes the read position.
  std::size_t used = 0;
  std::uint8_t lastRow = 0;
  for (std::size_t i = 1; i <= rows.size(); ++i) {
    if (rowNumbers[i] > lastRow) {
      ++lastRow;
      std::uint8_t lastColumn = 0;
      for (std::size_t j = 1; j < width; ++j) {
        if (columnNumbers[j] > lastColumn) {
          ++lastColumn;
          matrix[used++] = matrix[i * width + j];
        }
      }
    }
  }
  for (std::size_t i = 0; i < n; ++i) {
    first[i] = rowNumbers[first[i]];
    second[i] = columnNumbers[second[i]];
  }
  result.firstOf = first;
  result.secondOf = second;
  result.table = matrix.first(used);
  return true;
}

}  // namespace bn::draw
