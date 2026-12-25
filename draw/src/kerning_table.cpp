#include "draw/kerning_table.h"

#include <algorithm>
#include <array>

#include "core/checksum.h"
#include "core/endian.h"

namespace bn::draw {
namespace {

using Bytes = std::span<const std::uint8_t>;
constexpr std::size_t kMember = 4;  // Glyph, class.
constexpr std::size_t kPair = 6;    // Column, signed adjustment.
constexpr std::uint16_t kAbsent = 0xFFFF;

bool MembersGood(Bytes members, std::size_t groups) noexcept {
  for (std::size_t at = 0; at < members.size(); at += kMember) {
    if (core::LoadLe16(members, at + 2) >= groups ||
        (at != 0 && core::LoadLe16(members, at) <= core::LoadLe16(members, at - kMember))) {
      return false;
    }
  }
  return true;
}

// Find a glyph in a membership list or a column in a row.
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

std::uint16_t Group(Bytes members, std::uint32_t glyph) noexcept {
  const auto at = Find(members, kMember, glyph);
  return at == members.size() ? kAbsent : core::LoadLe16(members, at + 2);
}

// Number distinct nonempty rows or columns in order of first appearance.
// The matrix includes glyph zero, whose row and column are always empty.
std::uint8_t Number(Bytes matrix, std::span<std::uint8_t> groups, bool rows) noexcept {
  const auto n = groups.size();
  const auto same = [&](std::size_t a, std::size_t b) {
    for (std::size_t i = 0; i < n; ++i) {
      if (matrix[rows ? a * n + i : i * n + a] != matrix[rows ? b * n + i : i * n + b]) {
        return false;
      }
    }
    return true;
  };
  std::uint8_t count = 0;
  groups[0] = 0;
  for (std::size_t i = 1; i < n; ++i) {
    std::size_t j = 0;
    while (j < i && !same(i, j)) {
      ++j;
    }
    groups[i] = j == i ? ++count : groups[j];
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
  // Reuse the two class arrays for the 16-bit column numbers until the
  // matrix is complete. The size mask reflects the entire face.
  const auto numbers = work.first(n * 2);
  const auto matrix = work.subspan(n * 2, n * n);
  std::ranges::fill(matrix, std::uint8_t{0});
  const auto bit = size - 1U;
  if ((sizes_[bit / 8] & (1U << (bit % 8))) != 0) {
    for (std::size_t j = 1; j < n; ++j) {
      core::StoreLe16(numbers, j * 2, Group(seconds_, selected[j]));
    }
    for (std::size_t i = 1; i < n; ++i) {
      const std::size_t row = Group(firsts_, selected[i]);
      if (row == kAbsent) {
        continue;
      }
      const std::size_t begin = core::LoadLe32(starts_, row * 4);
      const std::size_t end = core::LoadLe32(starts_, (row + 1) * 4);
      const auto pairs = pairs_.subspan(begin * kPair, (end - begin) * kPair);
      for (std::size_t j = 1; j < n; ++j) {
        const auto col = core::LoadLe16(numbers, j * 2);
        if (col == kAbsent) {
          continue;
        }
        const auto at = Find(pairs, kPair, col);
        if (at != pairs.size()) {
          const std::int64_t amount = static_cast<std::int32_t>(core::LoadLe32(pairs, at + 2));
          const auto rounded = ((amount < 0 ? -amount : amount) * 8 * size + units_) / (2 * std::int64_t{units_});
          matrix[i * n + j] =
              static_cast<std::uint8_t>(std::clamp<std::int64_t>(amount < 0 ? -rounded : rounded, -128, 127));
        }
      }
    }
  }
  const auto first = numbers.first(n);
  const auto second = numbers.last(n);
  result.firsts = Number(matrix, first, true);
  result.seconds = Number(matrix, second, false);
  // Each class's first occurrence supplies its values. The destination
  // never overtakes the source, so no second matrix is needed.
  std::size_t used = 0;
  std::uint8_t rows = 0;
  for (std::size_t i = 1; i < n; ++i) {
    if (first[i] > rows) {
      ++rows;
      std::uint8_t columns = 0;
      for (std::size_t j = 1; j < n; ++j) {
        if (second[j] > columns) {
          ++columns;
          matrix[used++] = matrix[i * n + j];
        }
      }
    }
  }
  result.firstOf = first;
  result.secondOf = second;
  result.table = matrix.first(used);
  return true;
}

}  // namespace bn::draw
