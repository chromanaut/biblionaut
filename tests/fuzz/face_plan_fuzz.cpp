// The fuzz target for a built-in face's plan (draw/face_plan.h).
//
// The first four bytes of the input are a character to look up. The rest is a
// face plan for a stand-in font file of one byte. The target supplies the
// plan's checksums, except the font's.
//
// The target checks that a plan that Bind() rejects is empty, and that a plan
// that Bind() accepts returns what its records hold. It compares the lookup of
// the character with a linear search of the records. It also checks the
// ligatures, and the glyphs that no character maps to. The target ignores an
// input longer than 4,096 bytes.
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "core/checksum.h"
#include "core/endian.h"
#include "draw/face_plan.h"
#include "draw/kerning_table.h"
#include "fuzz_support.h"

namespace {
// Makes each checksum except the font's match the bytes that it covers, so that
// a changed record reaches the rules that check it. The kerning table holds a
// checksum of the glyph numbers and one of its own bytes, and the plan ends
// with a checksum of the whole plan.
void SupplyChecksums(std::span<std::uint8_t> bytes) {
  using bn::core::Crc32;
  using bn::core::LoadLe32;
  const auto end = bytes.size() - 4;
  if (bytes.size() >= 24) {
    const auto glyphs = 20 + std::size_t{4} * LoadLe32(bytes, 8);
    const auto ligatures = glyphs + std::size_t{4} * LoadLe32(bytes, 12);
    const auto kerning = ligatures + std::size_t{8} * LoadLe32(bytes, 16);
    if (kerning + bn::draw::KerningTable::kHeaderBytes + 4 <= end) {
      bn::core::StoreLe32(bytes, kerning + 8, Crc32(bytes.subspan(glyphs, ligatures - glyphs)));
      bn::core::StoreLe32(bytes, end - 4, Crc32(bytes.subspan(kerning, end - 4 - kerning)));
    }
  }
  bn::core::StoreLe32(bytes, end, Crc32(bytes.first(end)));
}
}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  using bn::core::LoadLe16;
  using bn::core::LoadLe32;
  using bn::draw::FacePlan;
  if (size < 8 || size > 4096) {
    return 0;
  }
  constexpr std::array<std::uint8_t, 1> kFont = {'F'};
  const auto query = LoadLe32(std::span(data, size), 0);
  std::vector<std::uint8_t> bytes(data + 4, data + size);
  SupplyChecksums(bytes);
  FacePlan plan;
  if (!plan.Bind(kFont, bytes)) {
    BN_FUZZ_CHECK(!plan.IsBound() && plan.Glyphs() == 0 && !plan.Kerning().IsOpen(), "a refused plan is empty");
    return 0;
  }
  BN_FUZZ_CHECK(bytes.size() >= 24 && plan.Kerning().IsOpen(), "the face includes a kerning image");
  BN_FUZZ_CHECK(LoadLe32(bytes, 0) == FacePlan::kMagic, "the plan has this version's format");
  const std::size_t characters = LoadLe32(bytes, 8);
  const std::size_t count = LoadLe32(bytes, 12);
  const std::size_t joins = LoadLe32(bytes, 16);
  BN_FUZZ_CHECK(characters < count && count <= size / 4 && joins <= 255, "the counts fit");
  const auto glyphs = 20 + 4 * characters;
  const auto ligatures = glyphs + 4 * count;
  BN_FUZZ_CHECK(ligatures + 8 * joins <= bytes.size() - 4 && count == plan.Glyphs() && joins == plan.Ligatures(),
                "the records fit");
  std::uint32_t found = 0;
  for (std::uint32_t i = 0; i < count; ++i) {
    const auto glyph = LoadLe32(bytes, glyphs + std::size_t{4} * i);
    BN_FUZZ_CHECK(plan.FontGlyph(i) == glyph && (i == 0) == (glyph == 0), "each index names the original glyph");
    BN_FUZZ_CHECK(glyph <= UINT16_MAX, "a font numbers its glyphs in 16 bits");
    if (i > 0 && i <= characters) {
      const auto code = LoadLe32(bytes, 20 + std::size_t{4} * (i - 1));
      BN_FUZZ_CHECK(plan.Index(code) == i && plan.Character(i) == code, "lookups agree in both directions");
      BN_FUZZ_CHECK(code <= 0x10FFFF, "each character is a code point");
      if (code == query) {
        found = i;
      }
    } else {
      BN_FUZZ_CHECK(plan.Character(i) == FacePlan::kUnencoded, "an unencoded glyph has no character");
    }
  }
  BN_FUZZ_CHECK(plan.Index(query) == found, "the lookup agrees with a linear search");
  for (std::size_t i = 0; i < joins; ++i) {
    const auto row = plan.LigatureAt(i);
    const auto at = ligatures + 8 * i;
    BN_FUZZ_CHECK(row.first == LoadLe16(bytes, at) && row.second == LoadLe16(bytes, at + 2) &&
                      row.third == LoadLe16(bytes, at + 4) && row.glyph == LoadLe16(bytes, at + 6),
                  "substitution order is preserved");
    BN_FUZZ_CHECK(row.first > 0 && row.first < count && row.second > 0 && row.second < count && row.third < count &&
                      row.glyph > 0 && row.glyph < count,
                  "all substitution indices belong to this face");
  }
  return 0;
}
