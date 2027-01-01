#include "font/shaping_trial.h"

#include <ft2build.h>  // IWYU pragma: keep (defines FT_FREETYPE_H)
#include FT_FREETYPE_H
#include FT_MODULE_H
#include FT_SYSTEM_H

#include <algorithm>

#include "core/checksum.h"

namespace bn::font_tool {

bool Matches(const ShapeSample& sample, fonts::ShapedLine line,
             std::span<const fonts::PositionedGlyph> glyphs) noexcept {
  if (line.status != fonts::ShapeStatus::kOk || line.count != sample.expected.size() || glyphs.size() < line.count ||
      line.rtl != sample.rtl) {
    return false;
  }
  std::int32_t advance = 0;
  for (std::size_t i = 0; i < line.count; ++i) {
    const auto& a = glyphs[i];
    const auto& b = sample.expected[i];
    if (a.glyph != b.glyph || a.cluster != b.cluster || a.x != b.x || a.y != b.y || a.advance != b.advance) {
      return false;
    }
    advance += b.advance;
  }
  return advance == line.advance;
}

namespace {
void* Resize(FT_Memory m, void* p, long n) {
  const auto& memory = *static_cast<fonts::ShapeMemory*>(m->user);
  return n < 0 ? nullptr : memory.resize(memory.context, p, static_cast<std::size_t>(n));
}

// Draws the whole line into a strip and computes a checksum of its pixels. The
// pixels also show errors in the overlap of marks and letters, which the glyph
// numbers do not show.
bool Draw(FT_Face face, std::span<const fonts::PositionedGlyph> glyphs, std::uint32_t& checksum,
          std::span<std::uint8_t> strip) {
  const auto round = [](std::int32_t value) {
    const auto fixed = std::int64_t{value};
    return static_cast<int>((fixed + (fixed < 0 ? -31 : 32)) / 64);
  };
  constexpr int kWidth = 256;
  constexpr int kBaseline = 44;
  std::ranges::fill(strip, std::uint8_t{0});
  bool ink = false;
  for (const auto& g : glyphs) {
    if (FT_Load_Glyph(face, g.glyph, FT_LOAD_NO_HINTING) != 0 ||
        FT_Render_Glyph(face->glyph, FT_RENDER_MODE_LIGHT) != 0) {
      return false;
    }
    const auto& bitmap = face->glyph->bitmap;
    const auto left = 8 + round(g.x) + face->glyph->bitmap_left;
    const auto top = kBaseline - round(g.y) - face->glyph->bitmap_top;
    if (bitmap.width == 0 || bitmap.rows == 0) {
      continue;
    }
    if (bitmap.pitch < 0 || bitmap.pixel_mode != FT_PIXEL_MODE_GRAY || left < 0 || top < 0 ||
        static_cast<unsigned>(left) + bitmap.width > kWidth ||
        static_cast<unsigned>(top) + bitmap.rows > strip.size() / kWidth) {
      return false;
    }
    for (unsigned y = 0; y < bitmap.rows; ++y) {
      for (unsigned x = 0; x < bitmap.width; ++x) {
        const auto pixel = bitmap.buffer[y * static_cast<unsigned>(bitmap.pitch) + x];
        auto& dst = strip[(static_cast<unsigned>(top) + y) * kWidth + static_cast<unsigned>(left) + x];
        dst = std::max(dst, pixel);
        ink |= pixel != 0;
      }
    }
  }
  checksum = core::Crc32(strip);
  return ink;
}
}  // namespace

bool RasterLine(fonts::ShapeMemory memory, FontBytes file, std::span<const fonts::PositionedGlyph> glyphs,
                std::uint32_t& checksum, std::span<std::uint8_t> packed) noexcept {
  FT_MemoryRec_ allocator{.user = &memory,
                          .alloc = [](FT_Memory m, long n) { return Resize(m, nullptr, n); },
                          .free = [](FT_Memory m, void* p) { Resize(m, p, 0); },
                          .realloc = [](FT_Memory m, long, long n, void* p) { return Resize(m, p, n); }};
  FT_Library library = nullptr;
  if (FT_New_Library(&allocator, &library) != 0) {
    return false;
  }
  FT_Add_Default_Modules(library);
  FT_Face face = nullptr;
  bool ok = false;
  if (FT_New_Memory_Face(library, file.data(), static_cast<FT_Long>(file.size()), 0, &face) == 0) {
    constexpr std::size_t kBytes = std::size_t{256} * 64;
    auto* strip = static_cast<std::uint8_t*>(memory.resize(memory.context, nullptr, kBytes));
    if (strip) {
      ok = FT_Set_Pixel_Sizes(face, 0, 30) == 0 && Draw(face, glyphs, checksum, {strip, kBytes});
      if (ok && !packed.empty()) {
        ok = packed.size() == kBytes / 4;
        if (ok) {
          // The display uses four levels, with white at 3 and the leftmost
          // pixel in the high bits.
          for (std::size_t i = 0; i < packed.size(); ++i) {
            unsigned group = 0;
            for (unsigned j = 0; j < 4; ++j) {
              const unsigned ink = (strip[4 * i + j] + 42U) / 85U;
              group = (group << 2U) | (3U - ink);
            }
            packed[i] = static_cast<std::uint8_t>(group);
          }
        }
      }
      memory.resize(memory.context, strip, 0);
    }
    FT_Done_Face(face);
  }
  FT_Done_Library(library);
  return ok;
}
}  // namespace bn::font_tool
