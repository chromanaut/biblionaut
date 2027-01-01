// The fuzz target for a built-in face's kerning table (draw/kerning_table.h).
//
// Byte 0 of the input selects a size, and the next eight bytes select the
// glyphs to kern, in addition to glyph 0. The rest is a kerning image, whose
// checksum the target supplies so that a changed table can still open.
//
// The target checks that Prepare() fails if its workspace is a byte too short,
// and that the classes that it makes give each pair of glyphs the same
// adjustment as Expected() does. It also checks that the class numbers follow
// the order of the glyphs, and that no class is all zeros or duplicates
// another. The target ignores an input longer than 4,096 bytes.
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <set>
#include <span>
#include <vector>

#include "core/checksum.h"
#include "core/endian.h"
#include "draw/kerning_table.h"
#include "fuzz_support.h"

namespace {
using bn::core::LoadLe16;
using bn::core::LoadLe32;
using bn::draw::KerningTable;
using Bytes = std::span<const std::uint8_t>;

// Returns the adjustment for a pair of glyphs, in quarters of a pixel, from a
// table that opened. It walks the lists from their start, where KerningTable
// uses binary searches.
std::int64_t Expected(Bytes image, std::uint16_t size, std::uint32_t first, std::uint32_t second) {
  const auto bit = size - 1U;
  if ((image[24 + bit / 8] & (1U << (bit % 8))) == 0) {
    return 0;
  }
  const std::size_t seconds = 36 + std::size_t{4} * LoadLe16(image, 12);
  const auto starts = seconds + std::size_t{4} * LoadLe16(image, 14);
  const auto pairs = starts + std::size_t{4} * (1U + LoadLe16(image, 16));
  BN_FUZZ_CHECK(pairs <= image.size() - 4, "the index fits the image");
  for (std::size_t i = 36; i < seconds; i += 4) {
    if (LoadLe16(image, i) != first) {
      continue;
    }
    const auto row = starts + std::size_t{4} * LoadLe16(image, i + 2);
    BN_FUZZ_CHECK(row + 8 <= pairs, "the row has a start and an end");
    for (auto j = seconds; j < starts; j += 4) {
      if (LoadLe16(image, j) != second) {
        continue;
      }
      const auto end = LoadLe32(image, row + 4);
      BN_FUZZ_CHECK(end <= (image.size() - 4 - pairs) / 6, "the row fits the image");
      for (auto at = LoadLe32(image, row); at < end; ++at) {
        const auto pair = pairs + std::size_t{6} * at;
        if (LoadLe16(image, pair) == LoadLe16(image, j + 2)) {
          const std::int64_t em = LoadLe32(image, 20);
          BN_FUZZ_CHECK(em > 0, "the font has units");
          const std::int64_t value = static_cast<std::int32_t>(LoadLe32(image, pair + 2));
          return std::clamp<std::int64_t>((4 * value * size + (value < 0 ? -em / 2 : em / 2)) / em, -128, 127);
        }
      }
    }
  }
  return 0;
}

void CheckOrder(Bytes classOf, std::size_t classes) {
  std::size_t last = 0;
  for (const std::size_t number : classOf) {
    BN_FUZZ_CHECK(number <= last + 1, "class numbers follow the order of the glyphs");
    last = std::max(last, number);
  }
  BN_FUZZ_CHECK(last == classes, "every class has a glyph");
}

// Checks that no row or column of a class table is all zeros or duplicates
// another. Row or column `i` begins at `i * apart`, and its values are `step`
// bytes apart.
void CheckDistinct(Bytes table, std::size_t lines, std::size_t length, std::size_t apart, std::size_t step) {
  std::set<std::vector<std::uint8_t>> seen{std::vector<std::uint8_t>(length)};
  for (std::size_t line = 0; line < lines; ++line) {
    std::vector<std::uint8_t> values(length);
    for (std::size_t i = 0; i < length; ++i) {
      values[i] = table[line * apart + i * step];
    }
    BN_FUZZ_CHECK(seen.insert(values).second, "no class is all zeros or duplicates another");
  }
}
}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size < 13 || size > 4096) {
    return 0;
  }
  const auto pixels = static_cast<std::uint16_t>(1U + data[0] % 96U);
  std::array<std::uint32_t, 9> glyphs{};
  for (std::size_t i = 1; i < glyphs.size(); ++i) {
    glyphs[i] = data[i];
  }
  std::vector<std::uint8_t> bytes(data + glyphs.size(), data + size);
  const auto tail = bytes.size() - 4;
  bn::core::StoreLe32(bytes, tail, bn::core::Crc32(Bytes(bytes).first(tail)));
  KerningTable table;
  if (!table.Open(bytes, 0, {})) {
    BN_FUZZ_CHECK(!table.IsOpen(), "a rejected table is closed");
    return 0;
  }
  std::array<std::uint8_t, KerningTable::WorkBytes(9)> work{};
  KerningTable::Classes result;
  BN_FUZZ_CHECK(!table.Prepare(glyphs, pixels, std::span(work).first(work.size() - 1), result), "a short buffer fails");
  BN_FUZZ_CHECK(table.Prepare(glyphs, pixels, work, result), "the stated workspace suffices");
  BN_FUZZ_CHECK(result.firstOf.size() == glyphs.size() && result.secondOf.size() == glyphs.size(),
                "each glyph has both class numbers");
  BN_FUZZ_CHECK(result.table.size() == std::size_t{result.firsts} * result.seconds,
                "the table has one entry per class pair");
  for (std::size_t i = 0; i < glyphs.size(); ++i) {
    for (std::size_t j = 0; j < glyphs.size(); ++j) {
      const auto row = result.firstOf[i];
      const auto column = result.secondOf[j];
      BN_FUZZ_CHECK(row <= result.firsts && column <= result.seconds, "classes stay within the table");
      const auto got = row == 0 || column == 0
                           ? 0
                           : static_cast<std::int8_t>(result.table[(row - 1U) * result.seconds + column - 1U]);
      const auto wanted = i == 0 || j == 0 ? 0 : Expected(bytes, pixels, glyphs[i], glyphs[j]);
      BN_FUZZ_CHECK(got == wanted, "the class table agrees with each pair");
    }
  }
  CheckOrder(result.firstOf, result.firsts);
  CheckOrder(result.secondOf, result.seconds);
  CheckDistinct(result.table, result.firsts, result.seconds, result.seconds, 1);
  CheckDistinct(result.table, result.seconds, result.firsts, 1, result.seconds);
  return 0;
}
