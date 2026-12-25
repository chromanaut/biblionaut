// Build the read-only input of the X4 paragraph check. The small face
// fits the same workspace whether measured in full or one paragraph at
// a time. The default face exercises the much larger on-flash tables.
#include <ft2build.h>  // IWYU pragma: keep (defines FT_FREETYPE_H)
#include FT_FREETYPE_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <span>
#include <vector>

#include "core/endian.h"
#include "draw/face_plan.h"
#include "draw/font.h"
#include "draw/kerning_table.h"
#include "font/paragraph_trial.h"
#include "font/preset.h"
#include "font/size_metrics.h"

namespace {
using Checksums = std::array<std::uint32_t, bn::font_tool::kTrialPages>;

bool Check(const bn::draw::FacePlan& plan, bool full, Checksums& sums) {
  FT_Library library = nullptr;
  if (FT_Init_FreeType(&library) != 0) {
    return false;
  }
  FT_Face face = nullptr;
  bool ok = FT_New_Memory_Face(library, plan.Font().data(), static_cast<FT_Long>(plan.Font().size()), 0, &face) == 0;
  if (ok) {
    bn::font_tool::ParagraphTrial trial;
    for (std::size_t step = 0; step < sums.size(); ++step) {
      bn::font_tool::PageResult result;
      const bool ready = trial.Page(face, plan, full, step, [] { return std::uint64_t{0}; }, result);
      constexpr std::array<std::size_t, 3> kMeasured = {31, 8, 0};
      const auto measured = full ? (step == 0 ? plan.Glyphs() : 0) : kMeasured[step];
      if (!ready || result.measured != measured || (!full && sums[step] != result.checksum)) {
        std::fprintf(stderr, "The %zu-glyph %s trial failed at step %zu.\n", plan.Glyphs(), full ? "full" : "paragraph",
                     step);
        ok = false;
        break;
      }
      sums[step] = result.checksum;
    }
    FT_Done_Face(face);
  }
  FT_Done_FreeType(library);
  return ok;
}
}  // namespace

int main(int argc, char** argv) {
  if (argc != 3) {
    return 1;
  }
  namespace font = bn::font_tool;
  namespace draw = bn::draw;
  std::ifstream input(argv[1], std::ios::binary);
  const std::vector<std::uint8_t> bytes{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
  constexpr std::array<font::CodePoints, 6> kSmall = {
      {{' ', '!'}, {',', '.'}, {'0', '9'}, {'A', 'P'}, {'V', 'V'}, {'a', 'z'}}};
  std::array<std::vector<std::uint8_t>, 2> images;
  Checksums sums{};
  for (std::size_t i = 0; i < images.size(); ++i) {
    const auto ranges = i == 0 ? std::span<const font::CodePoints>(kSmall)
                               : std::span<const font::CodePoints>(font::DefaultCharacters());
    font::SizeMetrics host;
    if (!host.Open(bytes, draw::FaceRole::kSans, ranges)) {
      std::fprintf(stderr, "Cannot open %s.\n", argv[1]);
      return 1;
    }
    images[i] = host.PlanImage();
    draw::FacePlan plan;
    if (!plan.Bind(bytes, images[i]) || (i == 0 && plan.Glyphs() != draw::KerningTable::kMostGlyphs)) {
      std::fprintf(stderr, "Invalid face plan for %s.\n", argv[1]);
      return 1;
    }
    if ((i == 0 && !Check(plan, true, sums)) || !Check(plan, false, sums)) {
      return 1;
    }
  }

  std::ofstream out(argv[2], std::ios::binary);
  const auto write = [&](std::span<const std::uint8_t> data) {
    std::array<std::uint8_t, 4> size{};
    bn::core::StoreLe32(size, 0, static_cast<std::uint32_t>(data.size()));
    for (const auto part : {std::span<const std::uint8_t>(size), data}) {
      for (const auto byte : part) {
        out.put(static_cast<char>(byte));
      }
    }
  };
  write(bytes);
  for (const auto& image : images) {
    write(image);
  }
  std::array<std::uint8_t, sizeof(std::uint32_t) * bn::font_tool::kTrialPages> checks{};
  for (std::size_t i = 0; i < sums.size(); ++i) {
    bn::core::StoreLe32(checks, 4 * i, sums[i]);
  }
  write(checks);
  out.close();
  if (!out) {
    std::fprintf(stderr, "Cannot write %s.\n", argv[2]);
    return 1;
  }
  return 0;
}
