#include "fonts/face_tables.h"

#include <ft2build.h>  // IWYU pragma: keep (defines FT_TRUETYPE_TABLES_H)
#include FT_TRUETYPE_TABLES_H

#include <algorithm>
#include <cmath>

#include "core/checksum.h"

namespace bn::fonts {
namespace {

// Converts `units` of a font whose em is `unitsToTheEm` units to pixels at
// `size`, rounded to the nearest pixel with halves rounded up.
std::int32_t PixelsOf(std::int32_t units, std::uint16_t size, std::uint32_t unitsToTheEm) {
  return static_cast<std::int32_t>(
      std::floor((static_cast<double>(units) * size / static_cast<double>(unitsToTheEm)) + 0.5));
}

// Converts a font's line, whose top is `top` and whose thickness is
// `thickness` in the font's units, to a face's line at `size`. The face's
// line is 0 thick, with its top at 0, if the font specifies no thickness, and
// is otherwise at least a pixel thick.
void LineOf(std::int32_t top, std::int32_t thickness, std::uint16_t size, std::uint32_t unitsToTheEm,
            std::int16_t& faceTop, std::uint16_t& faceThickness) {
  if (thickness <= 0 || unitsToTheEm == 0) {
    faceTop = 0;
    faceThickness = 0;
    return;
  }
  faceTop = static_cast<std::int16_t>(std::clamp<std::int32_t>(PixelsOf(top, size, unitsToTheEm), -32768, 32767));
  faceThickness =
      static_cast<std::uint16_t>(std::clamp<std::int32_t>(PixelsOf(thickness, size, unitsToTheEm), 1, 65535));
}

// Stores the underline and the strike-out of `face` at `size` in `built`: the
// top of each, measured from the baseline as the tables state it (OpenType's
// `post` and `OS/2`, which FreeType returns unchanged), and its thickness.
void LinesOf(FT_Face face, std::uint16_t size, FaceHeader& built) {
  const auto* post = static_cast<const TT_Postscript*>(FT_Get_Sfnt_Table(face, FT_SFNT_POST));
  if (post != nullptr) {
    LineOf(post->underlinePosition, post->underlineThickness, size, face->units_per_EM, built.underline,
           built.underlineThickness);
  }
  // FreeType reports a version of 0xFFFF for a font with no OS/2 table.
  const auto* os2 = static_cast<const TT_OS2*>(FT_Get_Sfnt_Table(face, FT_SFNT_OS2));
  if (os2 != nullptr && os2->version != 0xFFFFU) {
    LineOf(os2->yStrikeoutPosition, os2->yStrikeoutSize, size, face->units_per_EM, built.strikeout,
           built.strikeoutThickness);
  }
}

}  // namespace

FaceHeader FaceMetrics(FT_Face face, draw::FaceId id, std::uint16_t size) {
  const FT_Size_Metrics& metrics = face->size->metrics;
  FaceHeader built{.role = id.family.kind,
                   .style = id.style,
                   .size = size,
                   .ascent = static_cast<std::int16_t>((metrics.ascender + 63) / 64),
                   .descent = static_cast<std::int16_t>((-metrics.descender + 63) / 64),
                   .lineHeight = static_cast<std::uint16_t>((metrics.height + 32) / 64)};
  LinesOf(face, size, built);
  return built;
}

// The writer puts each face's pictures after its tables, in face order.
// Skip the checksum itself and those pixels. Keep the outlines at the end,
// since the pager measures them when it fits text beside a drop cap.
std::uint32_t LayoutChecksum(std::span<const std::uint8_t> image, std::size_t faces, std::size_t checksumAt) {
  std::uint32_t sum = core::Crc32(image.first(checksumAt));
  std::size_t from = checksumAt + 4;
  for (std::size_t i = 0; i < faces; ++i) {
    const std::size_t record = kHeaderBytes + (i * kFaceBytes);
    const std::size_t pictures = core::LoadLe32(image, record + 28);
    sum = core::Crc32(image.subspan(from, pictures - from), sum);
    from = pictures + core::LoadLe32(image, record + 32);
  }
  return core::Crc32(image.subspan(from), sum);
}

void PutHeader(std::span<std::uint8_t> image, std::size_t faces, std::size_t outlines) {
  image[0] = 'B';
  image[1] = 'N';
  image[2] = 'F';
  image[3] = 'N';
  image[4] = kVersion;
  image[5] = draw::kFontLayoutChecksum;
  Put16(image, 6, static_cast<std::uint32_t>(faces));
  Put16(image, 12, static_cast<std::uint32_t>(outlines));
  Put16(image, 14, static_cast<std::uint32_t>(faces));
}

}  // namespace bn::fonts
