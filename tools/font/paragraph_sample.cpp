// Writes the input of the paragraph check (docs/render-check.md): a font, two
// plans, a prebuilt face, and the expected checksums. The small plan fits in
// the workspace even when the check prepares all of it. The default plan does
// not.
//
// With --reader, writes the plan and the measurement tables that the tests of
// the reader's fonts use.
#include <ft2build.h>  // IWYU pragma: keep (defines FT_FREETYPE_H)
#include FT_FREETYPE_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <set>
#include <span>
#include <string_view>
#include <vector>

#include "core/endian.h"
#include "core/utf8.h"
#include "draw/face_plan.h"
#include "draw/font.h"
#include "draw/kerning_table.h"
#include "font/build.h"
#include "font/paragraph_trial.h"
#include "font/preset.h"
#include "font/reader_measure.h"
#include "font/size_metrics.h"
#include "fonts/runtime_face.h"
#include "hw/read_file.h"
#include "trials/font_sizes.h"

namespace {
namespace font = bn::font_tool;
using Checksums = std::array<std::uint32_t, font::kDefaultPages>;

bool WriteSeed(const char* path, const bn::draw::FacePlan& plan, bool runtime) {
  using Reader = font::ReaderMeasure;
  Reader::Work work;
  std::array<std::uint8_t, Reader::kTableBytes> tables{};
  font::SizeMetrics face;
  const auto text = runtime ? bn::trials::kRuntimeSample : Reader::kSeedText;
  if (!face.OpenMapped(plan, bn::draw::FaceRole::kSerif, {work.scratch, tables}) ||
      face.PrepareParagraph(Reader::kSize, text, bn::fonts::kSelectionLimit) !=
          font::SizeMetrics::Preparation::kReady) {
    std::fprintf(stderr, "The reader metric seed does not fit.\n");
    return false;
  }
  const auto image = std::span(tables).first(bn::core::LoadLe32(tables, 8));
  std::array<std::uint8_t, 4> checksum{};
  bn::fonts::RuntimeSelection selection;
  if (runtime && !selection.Select(plan, bn::trials::kRuntimeSample)) {
    return false;
  }
  bn::core::StoreLe32(checksum, 0, runtime ? selection.SeedChecksum(image) : Reader::SeedChecksum(plan, image));
  std::ofstream out(path, std::ios::binary);
  for (const auto byte : image) {
    out.put(static_cast<char>(byte));
  }
  for (const auto byte : checksum) {
    out.put(static_cast<char>(byte));
  }
  out.close();
  return out.good();
}

font::Built Fallback(const char* path) {
  font::Preset preset;
  preset.ok = true;
  preset.sizes = {31};
  preset.faces.push_back({.role = bn::draw::FaceRole::kSans, .path = path});
  std::set<std::uint32_t> codes{'-', 'x'};
  for (std::size_t at = 0; at < font::kMixedText.size();) {
    const auto ch = bn::core::CharacterAt(font::kMixedText, at);
    codes.insert(ch.codePoint);
    at += ch.bytes;
  }
  for (const auto code : codes) {
    preset.characters.emplace_back(code, code);
  }
  return font::BuildImage(preset);
}

bool Check(const bn::draw::FacePlan& plan, bool full, bn::draw::Face fallback, std::span<std::uint32_t> sums,
           bool bounded) {
  FT_Library library = nullptr;
  if (FT_Init_FreeType(&library) != 0) {
    return false;
  }
  FT_Face face = nullptr;
  bool ok = FT_New_Memory_Face(library, plan.Font().data(), static_cast<FT_Long>(plan.Font().size()), 0, &face) == 0;
  if (ok) {
    font::ParagraphBuffers buffers;
    font::ParagraphTrial trial;
    if (bounded) {
      buffers.Bind(trial);
    }
    for (std::size_t step = 0; step < sums.size(); ++step) {
      font::PageResult result;
      const bool ready = trial.Page(face, plan, full, fallback, step, [] { return std::uint64_t{0}; }, result);
      const bool compare = bounded || (!full && step < font::kTrialPages);
      if (!ready || !result.Matches(full, step) || (compare && sums[step] != result.checksum) ||
          (step == font::kMixedStep + 1 && sums[font::kMixedStep - 1] != result.checksum)) {
        std::fprintf(stderr, "The %zu-glyph %s trial failed at step %zu (measured %zu).\n", plan.Glyphs(),
                     full ? "full" : "paragraph", step, result.measured);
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
  const bool reader = argc >= 4 && argc <= 6 && std::string_view(argv[3]) == "--reader";
  if (argc != 3 && !reader) {
    return 1;
  }
  namespace draw = bn::draw;
  std::vector<std::uint8_t> bytes;
  if (!bn::hw::host::ReadWholeFile(argv[1], bytes)) {
    return 1;
  }
  if (reader) {
    font::SizeMetrics host;
    if (!host.Open(bytes, draw::FaceRole::kSerif, font::DefaultCharacters())) {
      return 1;
    }
    const auto plan = host.PlanImage();
    std::ofstream out(argv[2], std::ios::binary);
    for (const auto byte : plan) {
      out.put(static_cast<char>(byte));
    }
    out.close();
    draw::FacePlan bound;
    if (!out || !bound.Bind(bytes, plan)) {
      return 1;
    }
    if (argc >= 5 && !WriteSeed(argv[4], bound, false)) {
      return 1;
    }
    return argc == 6 && !WriteSeed(argv[5], bound, true) ? 1 : 0;
  }
  constexpr std::array<font::CodePoints, 6> kSmall = {
      {{' ', '!'}, {',', '.'}, {'0', '9'}, {'A', 'P'}, {'V', 'V'}, {'a', 'z'}}};
  std::array<std::vector<std::uint8_t>, 2> images;
  const auto built = Fallback(argv[1]);
  draw::FontImage fallback;
  if (!built.ok || fallback.Open(built.image) != draw::FontStatus::kOk) {
    std::fprintf(stderr, "Cannot build the fallback face: %s\n", built.error.c_str());
    return 1;
  }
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
    const auto expected = std::span(sums).first(i == 0 ? font::kTrialPages : font::kDefaultPages);
    for (const bool bounded : {false, true}) {
      if ((i == 0 && !Check(plan, true, fallback.FaceAt(0), expected, bounded)) ||
          !Check(plan, false, fallback.FaceAt(0), expected, bounded)) {
        return 1;
      }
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
  write(built.image);
  std::array<std::uint8_t, sizeof(std::uint32_t) * font::kDefaultPages> checks{};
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
