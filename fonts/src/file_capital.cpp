#include "fonts/file_capital.h"

#include <ft2build.h>  // IWYU pragma: keep
#include FT_OUTLINE_H
#include FT_TRUETYPE_TABLES_H

#include <algorithm>
#include <cstdint>
#include <utility>

#include "core/utf8.h"
#include "fonts/glyph.h"

namespace bn::fonts {
namespace {

// Returns the height of the font's capitals or of its x, in font units, or 0 if
// it has neither the height nor the letter. `recorded` is the field of the OS/2
// table that has the height, and `letter` is the letter to measure without it.
unsigned HeightOf(FT_Face face, FT_Short TT_OS2::* recorded, char letter) {
  const auto* os2 = static_cast<const TT_OS2*>(FT_Get_Sfnt_Table(face, FT_SFNT_OS2));
  if (os2 && os2->version >= 2 && os2->version != 0xffff && os2->*recorded > 0) {
    return static_cast<unsigned>(os2->*recorded);
  }
  const auto index = FT_Get_Char_Index(face, static_cast<FT_ULong>(letter));
  if (index == 0 || FT_Load_Glyph(face, index, FT_LOAD_NO_SCALE | FT_LOAD_NO_BITMAP) != 0) {
    return 0;
  }
  const auto top = face->glyph->metrics.horiBearingY;
  return top > 0 && top <= UINT16_MAX ? static_cast<unsigned>(top) : 0;
}

bool Measure(FT_Face face, layout::CapitalJob& job, unsigned cap) {
  auto& run = job.capital;
  const auto divisor = std::uint64_t{64} * cap;
  const auto size = (std::uint64_t{job.height} * face->units_per_EM + divisor / 2) / divisor;
  if (size == 0 || size > 1024 || FT_Set_Pixel_Sizes(face, 0, static_cast<unsigned>(size)) != 0) {
    return false;
  }
  run.pixels = static_cast<std::uint16_t>(size);
  run.xHeight = static_cast<std::uint16_t>(
      std::min<std::uint64_t>((size * HeightOf(face, &TT_OS2::sxHeight, 'x')) / face->units_per_EM, UINT16_MAX));
  run.italic = IsItalic(face);
  run.count = 0;
  for (std::size_t at = 0; at < job.text.size();) {
    const auto ch = core::CharacterAt(job.text, at);
    if (!ch.good || run.count == run.letters.size()) {
      return false;
    }
    const auto index = FT_Get_Char_Index(face, ch.codePoint);
    if (index == 0 || FT_Load_Glyph(face, index, FT_LOAD_NO_HINTING | FT_LOAD_NO_BITMAP) != 0 ||
        face->glyph->format != FT_GLYPH_FORMAT_OUTLINE) {
      return false;
    }
    FT_BBox box{};
    FT_Outline_Get_CBox(&face->glyph->outline, &box);
    if (box.xMin < -32768L * 64 || box.yMin < -32768L * 64 || box.xMax > 32767L * 64 || box.yMax > 32767L * 64 ||
        face->glyph->advance.x < 0 || face->glyph->advance.x > 65535L * 16) {
      return false;
    }
    // C++ division rounds toward zero, and the box must contain all of the ink.
    const auto floor = [](FT_Pos value) { return (value < 0 ? value - 63 : value) / 64; };
    const auto ceil = [](FT_Pos value) { return (value > 0 ? value + 63 : value) / 64; };
    const auto left = floor(box.xMin);
    const auto top = ceil(box.yMax);
    const auto width = ceil(box.xMax) - left;
    const auto height = top - floor(box.yMin);
    if (!std::in_range<std::uint8_t>(width) || !std::in_range<std::uint8_t>(height)) {
      return false;
    }
    run.letters[run.count++] = {
        index,
        {static_cast<std::uint16_t>((face->glyph->advance.x + 8) / 16), static_cast<std::uint8_t>(width),
         static_cast<std::uint8_t>(height), static_cast<std::int16_t>(left), static_cast<std::int16_t>(top)}};
    at += ch.bytes;
  }
  return run.count != 0;
}

struct Raster {
  const draw::LetterMeasures& ink;
  std::span<std::uint8_t> bytes;
  static void Spans(int y, int count, const FT_Span* spans, void* context) {
    const auto& target = *static_cast<Raster*>(context);
    const auto& box = target.ink;
    const int row = box.top - 1 - y;
    if (row < 0 || row >= box.height) {
      return;
    }
    for (int i = 0; i < count; ++i) {
      const auto& s = spans[i];
      const int left = s.x - box.left;
      const unsigned gray = (s.coverage + 42U) / 85U;
      for (int x = std::max(0, left); x < std::min<int>(box.width, left + s.len); ++x) {
        const auto pixel = static_cast<unsigned>(row * box.width + x);
        target.bytes[pixel / 4] |= static_cast<std::uint8_t>(gray << (6 - 2 * (pixel % 4)));
      }
    }
  }

  bool Paint(FT_GlyphSlot slot) {
    std::ranges::fill(bytes, std::uint8_t{0});
    FT_Raster_Params parameters{};
    parameters.flags = FT_RASTER_FLAG_AA | FT_RASTER_FLAG_DIRECT | FT_RASTER_FLAG_CLIP;
    parameters.gray_spans = Spans;
    parameters.user = this;
    // Draw in small tiles, because the memory that FreeType's rasterizer needs
    // grows with the width and the height of the clip box. Spans() writes the
    // two-bit bitmap directly, without a gray copy.
    constexpr long kTile = 48;
    const long right = ink.left + ink.width;
    for (long y = ink.top - ink.height; y < ink.top; y += kTile) {
      for (long x = ink.left; x < right; x += kTile) {
        parameters.clip_box = {x, y, std::min(x + kTile, right), std::min<long>(y + kTile, ink.top)};
        if (FT_Outline_Render(slot->library, &slot->outline, &parameters) != 0) {
          return false;
        }
      }
    }
    return true;
  }
};

bool Paint(FT_Face face, const layout::FileCapital& run, std::span<std::uint8_t> output) {
  if (run.count == 0 || run.count > run.letters.size() || run.pixels == 0 ||
      FT_Set_Pixel_Sizes(face, 0, run.pixels) != 0) {
    return false;
  }
  for (const auto& letter : std::span(run.letters).first(run.count)) {
    const auto length = draw::PictureBytes(letter.ink.width, letter.ink.height);
    if (length > output.size() || FT_Load_Glyph(face, letter.index, FT_LOAD_NO_HINTING | FT_LOAD_NO_BITMAP) != 0 ||
        face->glyph->format != FT_GLYPH_FORMAT_OUTLINE ||
        !Raster{letter.ink, output.first(length)}.Paint(face->glyph)) {
      return false;
    }
    output = output.subspan(length);
  }
  return true;
}
}  // namespace

bool ProcessCapital(FT_Face face, layout::CapitalJob& job) noexcept {
  using Action = layout::CapitalJob::Action;
  if (!face || !FT_IS_SCALABLE(face) || face->units_per_EM == 0) {
    return false;
  }
  if (job.action == Action::kPaint) {
    return Paint(face, job.capital, job.picture);
  }
  const auto cap = HeightOf(face, &TT_OS2::sCapHeight, 'H');
  if (cap == 0) {
    return false;
  }
  if (job.action == Action::kHeight) {
    job.height = static_cast<std::uint32_t>(std::uint64_t{job.height} * cap / face->units_per_EM);
    return job.height != 0;
  }
  return Measure(face, job, cap);
}
}  // namespace bn::fonts
