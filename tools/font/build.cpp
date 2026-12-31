#include "font/build.h"

#include <ft2build.h>  // IWYU pragma: keep (it defines FT_FREETYPE_H and the names like it)
#include FT_FREETYPE_H
#include FT_OUTLINE_H
#include FT_TRUETYPE_TABLES_H

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <map>
#include <memory>
#include <span>
#include <tuple>
#include <utility>

#include "core/arena.h"
#include "core/checksum.h"
#include "core/endian.h"
#include "draw/face_plan.h"
#include "draw/font.h"
#include "draw/kerning_table.h"
#include "draw/outline.h"
#include "font/face_plan.h"
#include "font/glyph.h"
#include "font/kerning.h"
#include "font/ligatures.h"
#include "font/metric_cache.h"
#include "font/size_metrics.h"
#include "font/small_capitals.h"

namespace bn::font_tool {

namespace {

constexpr std::size_t kHeaderBytes = 16;
constexpr std::size_t kFaceBytes = 48;
constexpr std::size_t kRangeBytes = 12;
constexpr std::size_t kGlyphBytes = 12;
constexpr std::size_t kMovedGlyphBytes = 14;  // In a face whose records store its glyphs' moves.
constexpr std::size_t kLigatureBytes = 8;
constexpr std::size_t kOutlineFaceBytes = 36;
constexpr std::size_t kOutlineGlyphBytes = 8;
constexpr std::size_t kLinesBytes = 8;
constexpr std::uint8_t kVersion = 2;

// Writes the low 16 bits of `value`, or all 32, at `at` in `out`.
void Put16(std::span<std::uint8_t> out, std::size_t at, std::uint32_t value) {
  core::StoreLe16(out, at, static_cast<std::uint16_t>(value));
}
void Put32(std::span<std::uint8_t> out, std::size_t at, std::uint32_t value) { core::StoreLe32(out, at, value); }
// Pads `out` with zeros to a multiple of four bytes, and returns its new size.
std::size_t Aligned(std::vector<std::uint8_t>& out) {
  out.resize((out.size() + 3) & ~std::size_t{3}, 0);
  return out.size();
}

// FreeType's library, and a font loaded with it, each freed when its object
// is destroyed.
class Library {
 public:
  Library() : ok_(FT_Init_FreeType(&library_) == 0) {}
  ~Library() {
    if (ok_) {
      FT_Done_FreeType(library_);
    }
  }
  Library(const Library&) = delete;
  Library& operator=(const Library&) = delete;
  bool Ok() const { return ok_; }
  FT_Library Get() const { return library_; }

 private:
  FT_Library library_ = nullptr;
  bool ok_ = false;
};

class Font {
 public:
  Font(FT_Library library, const std::string& path) : ok_(FT_New_Face(library, path.c_str(), 0, &face_) == 0) {}
  ~Font() {
    if (ok_) {
      FT_Done_Face(face_);
    }
  }
  Font(const Font&) = delete;
  Font& operator=(const Font&) = delete;
  bool Ok() const { return ok_; }
  FT_Face Get() const { return face_; }

 private:
  FT_Face face_ = nullptr;
  bool ok_ = false;
};

// A font that supplies a face's glyphs where the face's own font has none: a
// font that the preset names after the face's own, for the same role and
// style, and its file.
struct Lender {
  FT_Face face = nullptr;
  const FaceFile* file = nullptr;
};

// The font glyph number recorded for a glyph that a lender supplied. No glyph
// of a font has this number, since a font numbers its glyphs in 16 bits, so
// the face's kerning and ligatures, which come from its own font, match none
// of the lent glyphs.
constexpr std::uint32_t kLentGlyph = 0x10000;

// One face, rasterized: its glyphs in order, and the code points they
// belong to. Glyph 0 belongs to no code point.
struct DrawnFace {
  std::uint8_t family = 0;
  BuiltFace built;
  std::size_t blankBytes = 0;  // Shared by all glyphs of a measurement-only face.
  std::vector<Picture> glyphs;
  std::vector<std::uint32_t> codePoints;  // For glyphs 1 on.
  std::vector<std::uint32_t> fontGlyphs;  // The font's own number for each glyph, 0 on.
  KerningClasses kerning;
  draw::KerningTable::Classes mapped;
  FaceLigatures ligatures;
};

// One glyph's outline, as an image stores it, and the glyph's advance width
// in the font's units.
struct OutlinedGlyph {
  std::uint16_t advance = 0;
  std::vector<std::uint8_t> bytes;
};

// One face of outlines: its glyphs in the order of their code points.
struct OutlinedFace {
  std::uint8_t family = 0;
  BuiltOutlines built;
  std::vector<OutlinedGlyph> glyphs;
  std::vector<std::uint32_t> codePoints;
};

// Appends a number as an outline stores it: seven bits per byte, lowest bits
// first, with the top bit set in every byte but the last.
void PutNumber(std::vector<std::uint8_t>& out, std::uint32_t value) {
  while (value >= 0x80U) {
    out.push_back(static_cast<std::uint8_t>(value | 0x80U));
    value >>= 7U;
  }
  out.push_back(static_cast<std::uint8_t>(value));
}

// A number that may be negative, folded into an unsigned one.
std::uint32_t Folded(long value) {
  return value >= 0 ? static_cast<std::uint32_t>(value) * 2U : (static_cast<std::uint32_t>(-value) * 2U) - 1U;
}

// Encodes FreeType's outline of a glyph as draw/outline.h reads one. Returns
// false if the outline is larger than an image can hold: more points, a
// point further out, or more bytes.
bool OutlineBytes(const FT_Outline& outline, std::vector<std::uint8_t>& bytes) {
  bytes.clear();
  if (outline.n_points == 0) {
    return true;
  }
  if (static_cast<std::uint32_t>(outline.n_points) > draw::OutlineReader::kMostPoints) {
    return false;
  }
  PutNumber(bytes, static_cast<std::uint32_t>(outline.n_contours));
  long x = 0;
  long y = 0;
  int first = 0;
  for (int contour = 0; contour < outline.n_contours; ++contour) {
    const int last = outline.contours[contour];
    PutNumber(bytes, static_cast<std::uint32_t>(last - first + 1));
    for (int i = first; i <= last; ++i) {
      const FT_Vector& point = outline.points[i];
      if (std::labs(point.x) > draw::OutlineReader::kMostUnit || std::labs(point.y) > draw::OutlineReader::kMostUnit) {
        return false;
      }
      const auto tag = FT_CURVE_TAG(outline.tags[i]);
      const std::uint32_t kind = tag == FT_CURVE_TAG_ON ? 0U : tag == FT_CURVE_TAG_CONIC ? 1U : 2U;
      PutNumber(bytes, (Folded(point.x - x) << 2U) | kind);
      PutNumber(bytes, Folded(point.y - y));
      x = point.x;
      y = point.y;
    }
    first = last + 1;
  }
  return bytes.size() <= 65535;
}

// The height of the top of a character's outline above the baseline, in the
// font's units, or 0 if the font has no such character.
std::uint16_t TopOf(FT_Face face, std::uint32_t codePoint) {
  const FT_UInt index = FT_Get_Char_Index(face, codePoint);
  if (index == 0 || FT_Load_Glyph(face, index, FT_LOAD_NO_SCALE | FT_LOAD_NO_HINTING) != 0 ||
      face->glyph->format != FT_GLYPH_FORMAT_OUTLINE) {
    return 0;
  }
  FT_BBox box;
  FT_Outline_Get_CBox(&face->glyph->outline, &box);
  return static_cast<std::uint16_t>(std::clamp<long>(box.yMax, 0, 65535));
}

// Reads the outlines that `face` has of `characters`, and its metrics, in its
// own units. Returns false if its glyphs are not outlines.
bool OutlinesOf(FT_Face face, const FaceFile& file, const std::vector<CodePoints>& characters, OutlinedFace& outlined) {
  if (!FT_IS_SCALABLE(face) || face->units_per_EM == 0) {
    return false;
  }
  const auto* os2 = static_cast<const TT_OS2*>(FT_Get_Sfnt_Table(face, FT_SFNT_OS2));
  const bool says = os2 != nullptr && os2->version >= 2 && os2->version != 0xFFFFU;
  outlined.built = BuiltOutlines{
      .role = file.role,
      .style = file.style,
      .units = face->units_per_EM,
      .ascent = static_cast<std::int16_t>(std::clamp<long>(face->ascender, -32768, 32767)),
      .descent = static_cast<std::int16_t>(std::clamp<long>(-face->descender, -32768, 32767)),
      .capHeight = says && os2->sCapHeight > 0 ? static_cast<std::uint16_t>(os2->sCapHeight) : TopOf(face, 'H'),
      .xHeight = says && os2->sxHeight > 0 ? static_cast<std::uint16_t>(os2->sxHeight) : TopOf(face, 'x')};
  for (const auto& [first, last] : characters) {
    for (std::uint32_t codePoint = first; codePoint <= last; ++codePoint) {
      const FT_UInt index = FT_Get_Char_Index(face, codePoint);
      if (index == 0) {
        ++outlined.built.lacking;
        continue;
      }
      OutlinedGlyph glyph;
      if (FT_Load_Glyph(face, index, FT_LOAD_NO_SCALE | FT_LOAD_NO_HINTING) != 0 ||
          face->glyph->format != FT_GLYPH_FORMAT_OUTLINE || !OutlineBytes(face->glyph->outline, glyph.bytes)) {
        ++outlined.built.leftOut;
        continue;
      }
      glyph.advance = static_cast<std::uint16_t>(std::clamp<long>(face->glyph->metrics.horiAdvance, 0, 65535));
      outlined.built.points += static_cast<std::size_t>(face->glyph->outline.n_points);
      outlined.glyphs.push_back(std::move(glyph));
      outlined.codePoints.push_back(codePoint);
    }
  }
  outlined.built.glyphs = outlined.glyphs.size();
  return true;
}

// A table of a font file, by its four letters: empty if the font has none.
std::vector<std::uint8_t> FontTable(FT_Face face, char a, char b, char c, char d) {
  const FT_ULong tag = FT_MAKE_TAG(a, b, c, d);
  FT_ULong length = 0;
  if (FT_Load_Sfnt_Table(face, tag, 0, nullptr, &length) != 0 || length == 0) {
    return {};
  }
  std::vector<std::uint8_t> bytes(length);
  if (FT_Load_Sfnt_Table(face, tag, 0, bytes.data(), &length) != 0) {
    return {};
  }
  return bytes;
}

// The font's glyph numbers for the characters it covers, in the order of
// the characters. Adds those characters to `covered`, if there is one.
std::vector<std::uint16_t> GlyphsFor(FT_Face face, std::span<const CodePoints> characters,
                                     std::vector<std::uint32_t>* covered = nullptr) {
  std::vector<std::uint16_t> glyphs;
  for (const auto& [first, last] : characters) {
    for (std::uint32_t codePoint = first; codePoint <= last; ++codePoint) {
      const FT_UInt index = FT_Get_Char_Index(face, codePoint);
      if (index != 0 && index <= 0xFFFFU) {
        if (covered != nullptr) {
          covered->push_back(codePoint);
        }
        glyphs.push_back(static_cast<std::uint16_t>(index));
      }
    }
  }
  return glyphs;
}

// The kerning of the font `face` for `glyphs`, which are sorted and contain
// no duplicates.
FontKerning KerningOf(FT_Face face, const std::vector<std::uint16_t>& glyphs) {
  return ReadKerning(FontTable(face, 'G', 'P', 'O', 'S'), FontTable(face, 'G', 'D', 'E', 'F'), glyphs);
}

// Converts `kerning`, which is in the font's units and between the font's
// glyphs, to the classes and the table of a face at `size`, in `drawn`.
void KernFace(const FontKerning& kerning, std::uint16_t size, std::uint32_t unitsToTheEm, DrawnFace& drawn) {
  const std::vector<FacePair> pairs = FacePairsOf(kerning, drawn.fontGlyphs, size, unitsToTheEm);
  drawn.kerning = MakeKerningClasses(drawn.glyphs.size(), pairs);
  drawn.built.kernedPairs = drawn.kerning.pairs;
  drawn.built.kernFirsts = drawn.kerning.firsts;
  drawn.built.kernSeconds = drawn.kerning.seconds;
  drawn.built.kerned = drawn.kerning.fits && drawn.kerning.pairs > 0;
}

// Draws glyph `index` of `face`, whose size is already set (font/glyph.h).
// Returns false and sets `error` if FreeType cannot rasterize it, or if the
// result does not fit a record.
bool Draw(FT_Face face, FT_UInt index, bool lineUpStems, Picture& picture, GlyphWork& work, std::string& error) {
  switch (DrawGlyph(face, index, lineUpStems, picture, work)) {
    case DrawStatus::kDrawn:
      return true;
    case DrawStatus::kNotLoaded:
      error = "FreeType could not load glyph " + std::to_string(index);
      return false;
    case DrawStatus::kNotRendered:
      error = "FreeType could not render glyph " + std::to_string(index);
      return false;
    case DrawStatus::kNotGray:
      error = "FreeType did not render glyph " + std::to_string(index) + " in grays (is it a bitmap font?)";
      return false;
    case DrawStatus::kTooLarge:
      error = "glyph " + std::to_string(index) + " is too large for a record at this size";
      return false;
  }
  return false;
}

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
void LinesOf(FT_Face face, std::uint16_t size, BuiltFace& built) {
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

struct FacePlan {
  FontLigatures ligatures;
  std::vector<std::uint16_t> extra;   // Ligature glyphs with no character in the set.
  std::vector<std::uint16_t> glyphs;  // Sorted unique glyphs, including the extra glyphs.
};

// A character that the image draws with a glyph that no character maps to
// in the font, and that glyph.
using GlyphOf = std::pair<std::uint32_t, std::uint16_t>;

BuiltFace FaceMetrics(FT_Face face, const FaceFile& file, std::uint16_t size) {
  const FT_Size_Metrics& metrics = face->size->metrics;
  BuiltFace built{.role = file.role,
                  .style = file.style,
                  .size = size,
                  .ascent = static_cast<std::int16_t>((metrics.ascender + 63) / 64),
                  .descent = static_cast<std::int16_t>((-metrics.descender + 63) / 64),
                  .lineHeight = static_cast<std::uint16_t>((metrics.height + 32) / 64)};
  LinesOf(face, size, built);
  return built;
}

// Rasterizes one face of the preset at one size: its characters, with
// `forms` (its small capitals and old-style figures, sorted by the characters
// they are drawn as) placed among them in the order of those characters, and
// then `others`. A character that `face` has no glyph for is rasterized from
// the first of `lenders` that has one.
bool DrawFace(FT_Face face, const FaceFile& file, std::span<const Lender> lenders, std::uint16_t size,
              const std::vector<CodePoints>& characters, const std::vector<GlyphOf>& forms,
              const std::vector<std::uint16_t>& others, DrawnFace& drawn, std::string& error) {
  if (FT_Set_Pixel_Sizes(face, 0, size) != 0) {
    error = file.path + ": FreeType could not set the size " + std::to_string(size);
    return false;
  }
  for (const Lender& lender : lenders) {
    if (FT_Set_Pixel_Sizes(lender.face, 0, size) != 0) {
      error = lender.file->path + ": FreeType could not set the size " + std::to_string(size);
      return false;
    }
  }
  drawn.built = FaceMetrics(face, file, size);
  // An italic face's stems slant, so the builder leaves them where they are.
  const bool lineUpStems = (file.style & draw::kItalic) == 0;
  GlyphWork work;
  Picture missing;
  if (!Draw(face, 0, lineUpStems, missing, work, error)) {
    error.insert(0, file.path + ": ");
    return false;
  }
  drawn.built.pictureBytes = missing.bytes.size();
  drawn.built.stemsLinedUp = missing.stemsLinedUp ? 1 : 0;
  drawn.glyphs.push_back(std::move(missing));
  drawn.fontGlyphs.push_back(0);
  const auto drawFrom = [&](FT_Face from, const FaceFile& fromFile, std::uint32_t codePoint, FT_UInt index,
                            std::uint32_t fontGlyph) {
    Picture picture;
    if (!Draw(from, index, lineUpStems, picture, work, error)) {
      error.insert(0, fromFile.path + ": ");
      return false;
    }
    drawn.built.stemsLinedUp += picture.stemsLinedUp ? 1 : 0;
    if (codePoint == 'x') {
      drawn.built.xHeight = static_cast<std::uint16_t>(std::max(0, static_cast<int>(picture.top)));
    }
    drawn.built.pictureBytes += picture.bytes.size();
    drawn.glyphs.push_back(std::move(picture));
    drawn.codePoints.push_back(codePoint);
    drawn.fontGlyphs.push_back(fontGlyph);
    return true;
  };
  const auto drawOne = [&](std::uint32_t codePoint, FT_UInt index) {
    return drawFrom(face, file, codePoint, index, index);
  };
  // Returns the first lender that has a glyph for a character that the
  // face's own font lacks, and sets `index` to that glyph. Returns null if no
  // lender has one.
  const auto lenderOf = [&](std::uint32_t codePoint, FT_UInt& index) -> const Lender* {
    for (const Lender& lender : lenders) {
      index = FT_Get_Char_Index(lender.face, codePoint);
      if (index != 0) {
        return &lender;
      }
    }
    return nullptr;
  };
  // A small capital or an old-style figure goes where its code point falls
  // among the other characters, and replaces any glyph that the font has for
  // that code point.
  std::size_t form = 0;
  for (const auto& [first, last] : characters) {
    for (std::uint32_t codePoint = first; codePoint <= last; ++codePoint) {
      for (; form < forms.size() && forms[form].first < codePoint; ++form) {
        if (!drawOne(forms[form].first, forms[form].second)) {
          return false;
        }
      }
      if (form < forms.size() && forms[form].first == codePoint) {
        continue;
      }
      const FT_UInt index = FT_Get_Char_Index(face, codePoint);
      if (index != 0) {
        if (!drawOne(codePoint, index)) {
          return false;
        }
        continue;
      }
      FT_UInt lentIndex = 0;
      const Lender* lender = lenderOf(codePoint, lentIndex);
      if (lender == nullptr) {
        ++drawn.built.lacking;
        continue;
      }
      if (!drawFrom(lender->face, *lender->file, codePoint, lentIndex, kLentGlyph)) {
        return false;
      }
      ++drawn.built.lent;
    }
  }
  for (; form < forms.size(); ++form) {
    if (!drawOne(forms[form].first, forms[form].second)) {
      return false;
    }
  }
  for (const GlyphOf& drawnForm : forms) {
    if (drawnForm.first >= kFirstSmallCapital && drawnForm.first <= kFirstSmallCapital + ('z' - 'a')) {
      ++drawn.built.smallCapitals;
    } else {
      ++drawn.built.oldstyleFigures;
    }
  }
  // The glyphs that no character maps to, which stand for ligatures, go
  // after the rest.
  for (const std::uint16_t index : others) {
    Picture picture;
    if (!Draw(face, index, lineUpStems, picture, work, error)) {
      error.insert(0, file.path + ": ");
      return false;
    }
    drawn.built.stemsLinedUp += picture.stemsLinedUp ? 1 : 0;
    drawn.built.pictureBytes += picture.bytes.size();
    drawn.glyphs.push_back(std::move(picture));
    drawn.fontGlyphs.push_back(index);
  }
  drawn.built.glyphs = drawn.glyphs.size();
  drawn.built.ligatureGlyphs = others.size();
  return true;
}

// The glyphs that the font `face` substitutes under `feature` for the
// characters `from` to `to` (a to z for small capitals, 0 to 9 for old-style
// figures), paired with the characters that the image draws them as, `first`
// and those after it (font/small_capitals.h). Only the characters that are in
// `characters` and that the font has are included. A table that is cut short
// adds a warning to `warnings`, which names the table as one of `what`.
std::vector<GlyphOf> FormsOf(FT_Face face, const FaceFile& file, std::span<const CodePoints> characters,
                             std::uint32_t feature, std::uint32_t from, std::uint32_t to, std::uint32_t first,
                             const std::string& what, std::vector<std::string>& warnings) {
  std::vector<std::uint32_t> letters;
  std::vector<std::uint16_t> glyphs;
  for (std::uint32_t letter = from; letter <= to; ++letter) {
    const bool drawn = std::ranges::any_of(
        characters, [letter](const CodePoints& range) { return range.first <= letter && letter <= range.second; });
    const FT_UInt index = drawn ? FT_Get_Char_Index(face, letter) : 0;
    if (index != 0 && index <= 0xFFFFU) {
      letters.push_back(letter);
      glyphs.push_back(static_cast<std::uint16_t>(index));
    }
  }
  const FontSubstitutes found = ReadSubstitutes(FontTable(face, 'G', 'S', 'U', 'B'), feature, glyphs);
  if (found.damaged) {
    warnings.push_back(file.path + ": its table of " + what +
                       " is truncated, or points outside itself: the tool uses the part it can read");
  }
  std::vector<GlyphOf> forms;
  for (std::size_t i = 0; i < letters.size(); ++i) {
    if (found.glyphs[i] != 0) {
      forms.emplace_back(first + (letters[i] - from), found.glyphs[i]);
    }
  }
  return forms;
}

std::vector<GlyphOf> AlternateGlyphs(FT_Face face, const FaceFile& file, std::span<const CodePoints> characters,
                                     draw::LetterForms forms, std::vector<std::string>& warnings) {
  std::vector<GlyphOf> result;
  if (forms.oldstyleFigures) {
    result = FormsOf(face, file, characters, kOldstyleFiguresFeature, '0', '9', kFirstOldstyleFigure,
                     "old-style figures", warnings);
  }
  if (forms.smallCapitals) {
    const auto small = FormsOf(face, file, characters, kSmallCapitalsFeature, 'a', 'z', kFirstSmallCapital,
                               "small capitals", warnings);
    result.insert(result.end(), small.begin(), small.end());
  }
  return result;
}

// The ranges of `characters`, sorted and merged so that each code point
// appears once.
std::vector<CodePoints> InOrder(std::vector<CodePoints> characters) {
  std::ranges::sort(characters);
  std::vector<CodePoints> merged;
  for (const CodePoints& range : characters) {
    if (!merged.empty() && range.first <= merged.back().second + 1) {
      merged.back().second = std::max(merged.back().second, range.second);
    } else {
      merged.push_back(range);
    }
  }
  return merged;
}

// The error message for a file that FreeType cannot read.
std::string Unreadable(const FaceFile& file) {
  return file.path + ": FreeType cannot read it as a font (named on line " + std::to_string(file.line) + ")";
}

// Appends one face of outlines to the image, and fills in its record at
// `record`.
void WriteOutlines(OutlinedFace& face, std::size_t record, std::vector<std::uint8_t>& image) {
  std::vector<std::pair<std::uint32_t, std::uint32_t>> ranges;  // First code point, count.
  for (const std::uint32_t codePoint : face.codePoints) {
    if (!ranges.empty() && ranges.back().first + ranges.back().second == codePoint) {
      ++ranges.back().second;
    } else {
      ranges.emplace_back(codePoint, 1);
    }
  }
  const std::size_t rangesAt = Aligned(image);
  std::uint32_t glyph = 0;
  for (const auto& [first, count] : ranges) {
    const std::size_t at = image.size();
    image.resize(at + kRangeBytes, 0);
    Put32(image, at, first);
    Put32(image, at + 4, count);
    Put32(image, at + 8, glyph);
    glyph += count;
  }
  const std::size_t glyphsAt = Aligned(image);
  image.resize(glyphsAt + (face.glyphs.size() * kOutlineGlyphBytes), 0);
  std::vector<std::uint8_t> outlines;
  for (std::size_t g = 0; g < face.glyphs.size(); ++g) {
    const OutlinedGlyph& outlined = face.glyphs[g];
    const std::size_t at = glyphsAt + (g * kOutlineGlyphBytes);
    Put16(image, at, outlined.advance);
    Put16(image, at + 2, static_cast<std::uint32_t>(outlined.bytes.size()));
    Put32(image, at + 4, static_cast<std::uint32_t>(outlines.size()));
    outlines.insert(outlines.end(), outlined.bytes.begin(), outlined.bytes.end());
  }
  const std::size_t outlinesAt = image.size();
  image.insert(image.end(), outlines.begin(), outlines.end());
  face.built.outlineBytes = outlines.size();
  image[record] = std::to_underlying(face.built.role);
  image[record + 1] = face.built.style;
  Put16(image, record + 2, face.built.units);
  Put16(image, record + 4, static_cast<std::uint16_t>(face.built.ascent));
  Put16(image, record + 6, static_cast<std::uint16_t>(face.built.descent));
  Put16(image, record + 8, face.built.capHeight);
  Put16(image, record + 10, face.built.xHeight);
  Put32(image, record + 12, static_cast<std::uint32_t>(ranges.size()));
  Put32(image, record + 16, static_cast<std::uint32_t>(rangesAt));
  Put32(image, record + 20, static_cast<std::uint32_t>(face.glyphs.size()));
  Put32(image, record + 24, static_cast<std::uint32_t>(glyphsAt));
  Put32(image, record + 28, static_cast<std::uint32_t>(outlinesAt));
  Put32(image, record + 32, static_cast<std::uint32_t>(outlines.size()));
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

struct Range {
  std::uint32_t first;
  std::uint32_t count;
  std::uint32_t glyph;
};

// Only consecutive characters with consecutive glyphs can share a range.
void Ranges(std::size_t count, const auto& character, const auto& append) {
  Range run{};
  for (std::size_t i = 1; i < count; ++i) {
    const auto code = character(i);
    if (code == draw::FacePlan::kUnencoded) {
      continue;
    }
    if (run.count && run.first + run.count == code && run.glyph + run.count == i) {
      ++run.count;
    } else {
      if (run.count) {
        append(run);
      }
      run = {code, 1, static_cast<std::uint32_t>(i)};
    }
  }
  if (run.count) {
    append(run);
  }
}

// Both the offline writer and the bounded trial use this layout. Compute
// all offsets before writing so a short buffer leaves the old face intact.
struct FaceTables {
  std::span<Range> ranges;
  std::span<const FaceLigature> ligatures;
  std::span<const std::uint8_t> firstOf;
  std::span<const std::uint8_t> secondOf;
  std::span<const std::byte> pairs;
  std::size_t firsts;
  std::size_t seconds;
};

struct FaceLayout {
  bool moves;
  std::size_t rangesAt;
  std::size_t glyphsAt;
  std::size_t kerningAt;
  std::size_t ligaturesAt;
  std::size_t picturesAt;

  FaceLayout(std::size_t start, const FaceTables& tables, const auto& glyphs)
      : moves(std::ranges::any_of(glyphs,
                                  [](const auto& glyph) { return glyph.leftMoved != 0 || glyph.rightMoved != 0; })),
        rangesAt(start),
        glyphsAt(start + tables.ranges.size() * kRangeBytes),
        kerningAt(glyphsAt + glyphs.size() * (moves ? kMovedGlyphBytes : kGlyphBytes)),
        ligaturesAt(kerningAt + tables.pairs.size()),
        picturesAt(ligaturesAt + tables.ligatures.size() * kLigatureBytes) {
    // A later paragraph may add an earlier character. Sort the ranges
    // without changing the glyph numbers.
    std::ranges::sort(tables.ranges, {}, &Range::first);
  }

  void Put(std::span<std::uint8_t> image, std::size_t record, std::size_t lines, const BuiltFace& built,
           const FaceTables& tables, const auto& glyphs, std::size_t blankBytes) const {
    Put16(image, lines, static_cast<std::uint16_t>(built.underline));
    Put16(image, lines + 2, built.underlineThickness);
    Put16(image, lines + 4, static_cast<std::uint16_t>(built.strikeout));
    Put16(image, lines + 6, built.strikeoutThickness);

    for (std::size_t i = 0; i < tables.ranges.size(); ++i) {
      const auto at = rangesAt + i * kRangeBytes;
      const auto& range = tables.ranges[i];
      Put32(image, at, range.first);
      Put32(image, at + 4, range.count);
      Put32(image, at + 8, range.glyph);
    }
    const bool kerned = built.kerned;
    std::size_t picture = 0;
    for (std::size_t g = 0; g < glyphs.size(); ++g) {
      const auto& drawn = glyphs[g];
      const auto at = glyphsAt + g * (moves ? kMovedGlyphBytes : kGlyphBytes);
      Put16(image, at, drawn.advance);
      image[at + 2] = drawn.width;
      image[at + 3] = drawn.height;
      image[at + 4] = static_cast<std::uint8_t>(drawn.left);
      image[at + 5] = static_cast<std::uint8_t>(drawn.top);
      image[at + 6] = kerned ? tables.firstOf[g] : 0;
      image[at + 7] = kerned ? tables.secondOf[g] : 0;
      Put32(image, at + 8, static_cast<std::uint32_t>(picture));
      if (moves) {
        image[at + 12] = static_cast<std::uint8_t>(drawn.leftMoved);
        image[at + 13] = static_cast<std::uint8_t>(drawn.rightMoved);
      }

      if constexpr (requires { drawn.bytes; }) {
        picture += drawn.bytes.size();
      }
    }
    if (!tables.pairs.empty()) {
      std::memcpy(image.data() + kerningAt, tables.pairs.data(), tables.pairs.size());
    }
    for (std::size_t i = 0; i < tables.ligatures.size(); ++i) {
      const auto& ligature = tables.ligatures[i];
      const auto at = ligaturesAt + i * kLigatureBytes;
      Put16(image, at, ligature.first);
      Put16(image, at + 2, ligature.second);
      Put16(image, at + 4, ligature.third);
      Put16(image, at + 6, ligature.glyph);
    }
    picture += blankBytes;
    image[record] = std::to_underlying(built.role);
    image[record + 1] = built.style;
    Put16(image, record + 2, built.size);
    Put16(image, record + 4, static_cast<std::uint16_t>(built.ascent));
    Put16(image, record + 6, static_cast<std::uint16_t>(built.descent));
    Put16(image, record + 8, built.lineHeight);
    Put16(image, record + 10, built.xHeight);
    Put32(image, record + 12, static_cast<std::uint32_t>(tables.ranges.size()));
    Put32(image, record + 16, static_cast<std::uint32_t>(rangesAt));
    Put32(image, record + 20, static_cast<std::uint32_t>(glyphs.size()));
    Put32(image, record + 24, static_cast<std::uint32_t>(glyphsAt));
    Put32(image, record + 28, static_cast<std::uint32_t>(picturesAt));
    Put32(image, record + 32, static_cast<std::uint32_t>(picture));
    if (kerned) {
      Put32(image, record + 36, static_cast<std::uint32_t>(kerningAt));
      image[record + 40] = static_cast<std::uint8_t>(tables.firsts);
      image[record + 41] = static_cast<std::uint8_t>(tables.seconds);
    }
    if (!tables.ligatures.empty()) {
      image[record + 42] = static_cast<std::uint8_t>(tables.ligatures.size());
      Put32(image, record + 44, static_cast<std::uint32_t>(ligaturesAt));
    }
    image[record + 43] = moves ? 1 : 0;
  }
};

// Writes the faces into an image, followed by the faces of outlines.
bool Write(std::span<const NamedFamily> families, const std::vector<DrawnFace>& faces,
           std::vector<OutlinedFace>& outlines, std::vector<std::uint8_t>& image, std::string& error,
           bool fileFamilies = false) {
  if (faces.size() > draw::FontImage::kMostFaces) {
    error = "there are " + std::to_string(faces.size()) + " faces, and an image holds " +
            std::to_string(draw::FontImage::kMostFaces);
    return false;
  }
  if (outlines.size() > draw::FontImage::kMostOutlineFaces) {
    error = "there are " + std::to_string(outlines.size()) + " faces of outlines, and an image holds " +
            std::to_string(draw::FontImage::kMostOutlineFaces);
    return false;
  }
  // After the header: the faces' records, the records of the faces of
  // outlines, and the records of the faces' lines.
  const std::size_t linesAt = kHeaderBytes + (faces.size() * kFaceBytes) + (outlines.size() * kOutlineFaceBytes);
  const std::size_t checksumAt = linesAt + (faces.size() * kLinesBytes);
  image.assign(checksumAt + 4, 0);
  PutHeader(image, faces.size(), outlines.size());
  if (!families.empty()) {
    image[5] |= static_cast<std::uint8_t>(draw::kFontFamilies | (families.size() << 2U));
    for (const auto& face : faces) {
      image.push_back(face.family);
    }
    for (const auto& outline : outlines) {
      image.push_back(outline.family);
    }
    for (const auto& family : families) {
      const auto at = image.size();
      image.push_back(
          static_cast<std::uint8_t>(std::to_underlying(family.id.kind) | (fileFamilies ? draw::kFileFamily : 0U)));
      image.push_back(static_cast<std::uint8_t>(family.name.size()));
      image.insert(image.end(), family.name.begin(), family.name.end());
      image.resize(at + draw::kFamilyRecordBytes, 0);
    }
  }
  for (std::size_t i = 0; i < faces.size(); ++i) {
    const DrawnFace& face = faces[i];
    const std::size_t lines = linesAt + (i * kLinesBytes);
    std::vector<Range> ranges;
    Ranges(
        face.codePoints.size() + 1, [&](std::size_t g) { return face.codePoints[g - 1]; },
        [&](Range range) { ranges.push_back(range); });
    const bool mapped = !face.mapped.firstOf.empty();
    const FaceTables tables{ranges,
                            face.ligatures.ligatures,
                            mapped ? face.mapped.firstOf : std::span(face.kerning.firstOf),
                            mapped ? face.mapped.secondOf : std::span(face.kerning.secondOf),
                            !face.built.kerned ? std::span<const std::byte>{}
                            : mapped           ? std::as_bytes(face.mapped.table)
                                               : std::as_bytes(std::span(face.kerning.table)),
                            face.kerning.firsts,
                            face.kerning.seconds};
    const FaceLayout layout(Aligned(image), tables, face.glyphs);
    image.resize(layout.picturesAt, 0);
    layout.Put(image, kHeaderBytes + i * kFaceBytes, lines, face.built, tables, face.glyphs, face.blankBytes);
    for (const Picture& drawn : face.glyphs) {
      image.insert(image.end(), drawn.bytes.begin(), drawn.bytes.end());
    }
    image.resize(image.size() + face.blankBytes, 0);
  }
  for (std::size_t i = 0; i < outlines.size(); ++i) {
    WriteOutlines(outlines[i], kHeaderBytes + (faces.size() * kFaceBytes) + (i * kOutlineFaceBytes), image);
  }
  if (image.size() > std::numeric_limits<std::uint32_t>::max()) {
    error = "the image would be larger than 4 GB";
    return false;
  }
  Put32(image, 8, static_cast<std::uint32_t>(image.size()));
  Put32(image, checksumAt, LayoutChecksum(image, faces.size(), checksumAt));
  return true;
}

// Reads the font's ligatures for `glyphs`, once for all sizes, and adds the
// glyphs that they draw. The caller reads the kerning of the plan's glyphs.
// `glyphs` may be in any order and contain duplicates. The builder adds its
// small capitals and old-style figures to them first.
FacePlan PlanFor(FT_Face face, std::vector<std::uint16_t> glyphs) {
  std::ranges::sort(glyphs);
  glyphs.erase(std::ranges::unique(glyphs).begin(), glyphs.end());
  FacePlan plan;
  plan.ligatures = ReadLigatures(FontTable(face, 'G', 'S', 'U', 'B'), glyphs);
  for (const auto glyph : LigatureGlyphs(plan.ligatures)) {
    if (!std::ranges::binary_search(glyphs, glyph)) {
      plan.extra.push_back(glyph);
    }
  }
  glyphs.insert(glyphs.end(), plan.extra.begin(), plan.extra.end());
  std::ranges::sort(glyphs);
  plan.glyphs = std::move(glyphs);
  return plan;
}

}  // namespace

MeasurementPlan PlanMeasurements(FT_Face face, std::span<const CodePoints> ranges, KerningSource source,
                                 draw::LetterForms forms) {
  MeasurementPlan plan;
  auto glyphs = GlyphsFor(face, ranges, &plan.characters);
  // Insert the substitutions before assigning plan indices or deriving
  // ligatures and kerning. A real cmap entry at a reserved code point
  // must not masquerade as a requested form.
  if (forms.smallCapitals || forms.oldstyleFigures) {
    std::vector<std::string> warnings;
    const auto alternates = AlternateGlyphs(face, {}, ranges, forms, warnings);
    if (!warnings.empty()) {
      return {};
    }
    for (const auto& [code, glyph] : alternates) {
      const auto at = std::ranges::lower_bound(plan.characters, code);
      const auto position = glyphs.begin() + (at - plan.characters.begin());
      if (at != plan.characters.end() && *at == code) {
        *position = glyph;
      } else {
        glyphs.insert(position, glyph);
        plan.characters.insert(at, code);
      }
    }
  }
  plan.fontGlyphs.push_back(0);
  plan.fontGlyphs.insert(plan.fontGlyphs.end(), glyphs.begin(), glyphs.end());
  auto features = PlanFor(face, std::move(glyphs));
  plan.fontGlyphs.insert(plan.fontGlyphs.end(), features.extra.begin(), features.extra.end());
  plan.ligatures = FaceLigaturesOf(features.ligatures, plan.fontGlyphs);
  if (source == KerningSource::kFont) {
    plan.kerning =
        KerningIndex::Read(FontTable(face, 'G', 'P', 'O', 'S'), FontTable(face, 'G', 'D', 'E', 'F'), features.glyphs);
  }
  return plan;
}

bool MeasureFace(FT_Face face, const FaceFile& file, const MeasurementPlan& plan,
                 std::span<const std::uint32_t> selected, const draw::Face& previous, std::uint16_t size,
                 MeasuredFace& result) {
  if (!previous.Valid() && FT_Set_Pixel_Sizes(face, 0, size) != 0) {
    return false;
  }
  std::vector<DrawnFace> faces(1);
  auto& drawn = faces.front();
  drawn.built = FaceMetrics(face, file, size);
  GlyphWork work;
  result.measured = 0;
  const bool canonical = selected.size() == plan.Glyphs() && std::ranges::is_sorted(selected);
  std::map<std::uint32_t, std::uint16_t> local;
  drawn.glyphs.resize(selected.size());
  drawn.fontGlyphs.reserve(selected.size());
  for (std::size_t i = 0; i < selected.size(); ++i) {
    const auto full = selected[i];
    const auto number = plan.FontGlyph(full);
    drawn.fontGlyphs.push_back(number);
    // The image's ligature records can only name the first 65536 glyphs.
    if (!canonical && i <= UINT16_MAX && plan.Ligatures() != 0) {
      local.emplace(full, static_cast<std::uint16_t>(i));
    }
    auto& glyph = drawn.glyphs[i];
    if (i < previous.Glyphs()) {
      draw::Glyph kept;
      if (!previous.GlyphAt(static_cast<std::uint32_t>(i), kept)) {
        return false;
      }
      glyph.advance = kept.advance;
      glyph.width = kept.width;
      glyph.height = kept.height;
      glyph.left = kept.left;
      glyph.top = kept.top;
      glyph.leftMoved = kept.leftMoved;
      glyph.rightMoved = kept.rightMoved;
    } else {
      if (MeasureGlyph(face, number, (file.style & draw::kItalic) == 0, glyph, work) != DrawStatus::kDrawn) {
        return false;
      }
      ++result.measured;
    }
    if (i != 0) {
      const auto code = plan.Character(full);
      drawn.codePoints.push_back(code);
      if (code == 'x') {
        drawn.built.xHeight = static_cast<std::uint16_t>(std::max(0, static_cast<int>(glyph.top)));
      }
    }
    // FaceMeasure distinguishes spaces from ink by their bounds. All
    // measurement records can point at the same blank area.
    drawn.blankBytes = std::max(drawn.blankBytes, draw::PictureBytes(glyph.width, glyph.height));
  }
  // Keep the original lookup order and truncation, including glyphs
  // assigned to encoded characters outside the paragraph.
  for (std::size_t i = 0; i < plan.Ligatures(); ++i) {
    const auto row = plan.LigatureAt(i);
    if (canonical) {
      drawn.ligatures.ligatures.push_back(row);
    } else {
      const auto first = local.find(row.first);
      const auto second = local.find(row.second);
      const auto third = local.find(row.third);
      const auto glyph = local.find(row.glyph);
      if (first != local.end() && second != local.end() && third != local.end() && glyph != local.end()) {
        drawn.ligatures.ligatures.push_back({first->second, second->second, third->second, glyph->second});
      }
    }
  }
  if (plan.MappedKerning().IsOpen()) {
    if (!plan.MappedKerning().Prepare(drawn.fontGlyphs, size, plan.work, drawn.mapped)) {
      return false;
    }
    drawn.kerning.firsts = drawn.mapped.firsts;
    drawn.kerning.seconds = drawn.mapped.seconds;
    drawn.built.kerned = !drawn.mapped.table.empty();
  } else {
    // If the complete face would omit kerning because of the class limit,
    // a small subset must not silently enable it. Few fonts, if any, need the
    // full set's classes counted at this size to tell.
    if (!previous.Valid()) {
      result.kerningFits = canonical || plan.kerning.FitsAtEverySize() ||
                           plan.kerning.ClassesFor(plan.fontGlyphs, size, face->units_per_EM).fits;
    }
    if (result.kerningFits) {
      drawn.kerning = plan.kerning.ClassesFor(drawn.fontGlyphs, size, face->units_per_EM);
      drawn.built.kerned = drawn.kerning.fits && drawn.kerning.pairs > 0;
    }
  }
  std::vector<OutlinedFace> outlines;
  std::string error;
  return Write({}, faces, outlines, result.tables, error);
}

SizeMetrics::Preparation MeasureParagraph(FT_Face face, const FaceFile& file, const draw::FacePlan& plan,
                                          std::uint16_t size, core::Arena& scratch, GlyphWork& work,
                                          ParagraphFace& result, ParagraphTimes* times) {
  using Preparation = SizeMetrics::Preparation;
  // The checksum identifies the actual file, including its style.
  auto* cache = result.cache;
  if (face == nullptr && (!cache || result.lines.height == 0)) {
    return Preparation::kNeedFont;
  }
  const auto start = ParagraphTimes::Read(times);
  const auto selected = result.selected;
  const auto count = selected.size();
  const auto numbers = scratch.AllocateArray<std::uint32_t>(count);
  const auto ranges = scratch.AllocateArray<Range>(count);
  const auto glyphs = scratch.AllocateArray<GlyphMetrics>(count);
  const auto joins = scratch.AllocateArray<FaceLigature>(plan.Ligatures());
  const auto buffer = scratch.AllocateArray<std::uint8_t>(draw::KerningTable::WorkBytes(count));
  if (scratch.FailureCount() != 0 || buffer.empty()) {
    return Preparation::kLimit;
  }
  for (std::size_t i = 0; i < count; ++i) {
    numbers[i] = plan.FontGlyph(selected[i]);
  }
  draw::KerningTable::Classes kern;
  if (!plan.Kerning().Prepare(numbers, size, buffer, kern)) {
    return Preparation::kFailed;
  }
  std::size_t runs = 0;
  Ranges(
      count, [&](std::size_t g) { return plan.Character(selected[g]); }, [&](Range range) { ranges[runs++] = range; });
  // Preserve the plan's order. Zero as a third letter maps to zero.
  const auto local = [&](std::uint16_t index) {
    return static_cast<std::uint16_t>(std::ranges::find(selected, index) - selected.begin());
  };
  std::size_t kept = 0;
  for (std::size_t i = 0; i < joins.size(); ++i) {
    const auto row = plan.LigatureAt(i);
    const FaceLigature join{local(row.first), local(row.second), local(row.third), local(row.glyph)};
    if (join.first < count && join.second < count && join.third < count && join.glyph < count) {
      joins[kept++] = join;
    }
  }

  const auto oldSize = result.previous.Size();
  const auto prepared = ParagraphTimes::Read(times);
  if (times) {
    times->tables += prepared - start;
  }
  if (face && oldSize != size) {
    if (FT_Set_Pixel_Sizes(face, 0, size) != 0) {
      return Preparation::kFailed;
    }
    if (times) {
      times->size += ParagraphTimes::Read(times) - prepared;
    }
  }
  const auto& lines = result.lines;
  auto built = face ? FaceMetrics(face, file, size)
                    : BuiltFace{.role = file.role,
                                .style = file.style,
                                .size = size,
                                .ascent = lines.ascent,
                                .descent = lines.descent,
                                .lineHeight = lines.height,
                                .underline = lines.lines.underline,
                                .underlineThickness = lines.lines.underlineThickness,
                                .strikeout = lines.lines.strikeout,
                                .strikeoutThickness = lines.lines.strikeoutThickness};
  built.kerned = !kern.table.empty();
  std::size_t blank = 0;
  for (std::size_t i = 0; i < count; ++i) {
    const auto old = result.previousIndices;
    const auto at = std::ranges::find(old, selected[i]);
    auto& glyph = glyphs[i];
    if (oldSize == size && at != old.end()) {
      draw::Glyph previous;
      if (!result.previous.GlyphAt(static_cast<std::uint32_t>(at - old.begin()), previous)) {
        return Preparation::kFailed;
      }
      glyph = {previous.advance, previous.width,     previous.height,    previous.left,
               previous.top,     previous.leftMoved, previous.rightMoved};
    } else if (!cache || !cache->Find(plan.Checksum(), numbers[i], size, glyph)) {
      // A probe without FreeType must leave the previous tables intact.
      if (!face) {
        return Preparation::kNeedFont;
      }
      Picture measured;
      DrawTimes glyphTimes{.now = times ? times->now : nullptr};
      if (MeasureGlyph(face, numbers[i], (file.style & draw::kItalic) == 0, measured, work,
                       times ? &glyphTimes : nullptr, plan.LightHint(numbers[i])) != DrawStatus::kDrawn) {
        return Preparation::kFailed;
      }
      if (times) {
        times->Add(glyphTimes);
      }
      ++result.measured;
      glyph = {measured.advance, measured.width,     measured.height,    measured.left,
               measured.top,     measured.leftMoved, measured.rightMoved};
      if (cache) {
        cache->Remember(plan.Checksum(), numbers[i], size, glyph);
      }
    }
    if (plan.Character(selected[i]) == 'x') {
      built.xHeight = static_cast<std::uint16_t>(std::max(0, static_cast<int>(glyph.top)));
    }
    blank = std::max(blank, draw::PictureBytes(glyph.width, glyph.height));
  }

  const auto writing = ParagraphTimes::Read(times);
  constexpr auto kLinesAt = kHeaderBytes + kFaceBytes;
  constexpr auto kChecksumAt = kLinesAt + kLinesBytes;
  const FaceTables tables{ranges.first(runs),        joins.first(kept), kern.firstOf, kern.secondOf,
                          std::as_bytes(kern.table), kern.firsts,       kern.seconds};
  const FaceLayout layout(kChecksumAt + 4, tables, glyphs);
  const auto bytes = layout.picturesAt + blank;
  if (bytes > result.tables.size()) {
    if (times) {
      times->tables += ParagraphTimes::Read(times) - writing;
    }
    // The old image is intact. A cache miss must still draw at its size.
    if (face && oldSize != 0 && oldSize != size && FT_Set_Pixel_Sizes(face, 0, oldSize) != 0) {
      return Preparation::kFailed;
    }
    return Preparation::kLimit;
  }
  result.tables = result.tables.first(bytes);
  std::ranges::fill(result.tables, std::uint8_t{0});
  PutHeader(result.tables, 1, 0);
  layout.Put(result.tables, kHeaderBytes, kLinesAt, built, tables, glyphs, blank);
  Put32(result.tables, 8, static_cast<std::uint32_t>(bytes));
  Put32(result.tables, kChecksumAt, LayoutChecksum(result.tables, 1, kChecksumAt));
  if (times) {
    times->tables += ParagraphTimes::Read(times) - writing;
  }
  return Preparation::kReady;
}

Built BuildImage(const Preset& preset) {
  Built built;
  const Library library;
  if (!library.Ok()) {
    built.error = "the tool cannot initialize FreeType";
    return built;
  }
  const std::vector<CodePoints> characters =
      InOrder(preset.characters.empty() ? DefaultCharacters() : preset.characters);

  // The code that reads the image draws a style that a role lacks in the
  // nearest style the role has. Only the serif and the sans are expected to
  // have all four styles: a monospace face has a regular and a bold, and the
  // fallback a regular, so the builder does not check for their other styles.
  for (const FaceFile& named : preset.faces) {
    if (named.style != 0 || (named.role != draw::FaceRole::kSerif && named.role != draw::FaceRole::kSans)) {
      continue;
    }
    for (std::uint8_t style = 1; style <= (draw::kBold | draw::kItalic); ++style) {
      const bool given = std::ranges::any_of(preset.faces, [&](const FaceFile& face) {
        return face.role == named.role && face.family == named.family && face.style == style;
      });
      if (!given) {
        built.warnings.push_back(std::string(RoleName(named.role)) + " " + std::string(StyleName(style)) +
                                 " is not named: the firmware draws the nearest style the role has in its place");
      }
    }
  }
  if (std::ranges::none_of(preset.faces, [](const FaceFile& face) { return face.style == 0; })) {
    built.warnings.push_back("no role has a regular face");
  }

  // Sorted by role, family and style, with the files of one face kept in the order
  // the preset names them. The first is the face's font, and the files after
  // it supply the glyphs it lacks.
  std::vector<FaceFile> files = preset.faces;
  std::ranges::stable_sort(files, [](const FaceFile& a, const FaceFile& b) {
    return std::tie(a.role, a.family, a.style) < std::tie(b.role, b.family, b.style);
  });
  const auto sameFace = [](const FaceFile& a, const FaceFile& b) {
    return a.role == b.role && a.family == b.family && a.style == b.style;
  };
  const std::vector<CodePoints> outlineCharacters = InOrder(preset.outlines);
  std::vector<DrawnFace> faces;
  std::vector<OutlinedFace> outlines;
  for (std::size_t named = 0; named < files.size(); ++named) {
    const FaceFile& file = files[named];
    if (named > 0 && sameFace(files[named - 1], file)) {
      continue;
    }
    const Font font(library.Get(), file.path);
    if (!font.Ok()) {
      built.error = Unreadable(file);
      return built;
    }
    std::vector<std::unique_ptr<Font>> lenderFonts;
    std::vector<Lender> lenders;
    for (std::size_t after = named + 1; after < files.size() && sameFace(files[after], file); ++after) {
      lenderFonts.push_back(std::make_unique<Font>(library.Get(), files[after].path));
      if (!lenderFonts.back()->Ok()) {
        built.error = Unreadable(files[after]);
        return built;
      }
      lenders.push_back({.face = lenderFonts.back()->Get(), .file = &files[after]});
    }
    // Drop caps never use monospace or interface faces.
    if (!outlineCharacters.empty() && file.role != draw::FaceRole::kMono && file.role != draw::FaceRole::kUi) {
      OutlinedFace outlined;
      outlined.family = file.family;
      if (OutlinesOf(font.Get(), file, outlineCharacters, outlined)) {
        outlines.push_back(std::move(outlined));
      } else {
        built.warnings.push_back(file.path + ": its glyphs are not outlines, so the image has no outlines for " +
                                 std::string(RoleName(file.role)) + " " + std::string(StyleName(file.style)));
      }
    }
    if (preset.runtimeReading && file.role != draw::FaceRole::kUi && file.role != draw::FaceRole::kFallback) {
      continue;
    }
    // The builder reads the font's ligatures and its kerning once each, in
    // the font's own glyph numbers and units, and converts them for each
    // size. It rasterizes a glyph that stands for a ligature and belongs to
    // no character with the face's glyphs, and kerns it. Where the preset
    // requests them, a serif or sans face's old-style figures 0 to 9 and
    // small capitals of a to z, in the order of the characters they are
    // drawn as, are kerned as its other glyphs are.
    std::vector<GlyphOf> forms;
    if (file.role == draw::FaceRole::kSerif || file.role == draw::FaceRole::kSans) {
      forms = AlternateGlyphs(font.Get(), file, characters,
                              {.smallCapitals = preset.smallCapitals, .oldstyleFigures = preset.oldstyleFigures},
                              built.warnings);
    }
    auto glyphs = GlyphsFor(font.Get(), characters);
    for (const auto& form : forms) {
      glyphs.push_back(form.second);
    }
    const FacePlan plan = PlanFor(font.Get(), std::move(glyphs));
    const auto& ligatures = plan.ligatures;
    const auto kerning = KerningOf(font.Get(), plan.glyphs);
    if (ligatures.damaged) {
      built.warnings.push_back(file.path +
                               ": its table of ligatures is truncated, or points outside itself: the tool uses the "
                               "part it can read");
    }
    if (kerning.damaged) {
      built.warnings.push_back(file.path +
                               ": its tables of kerning are truncated, or point outside themselves: the tool uses "
                               "the parts it can read");
    }
    const auto& sizes = file.role == draw::FaceRole::kUi && !preset.uiSizes.empty() ? preset.uiSizes : preset.sizes;
    for (const std::uint16_t size : sizes) {
      DrawnFace drawn;
      drawn.family = file.family;
      if (!DrawFace(font.Get(), file, lenders, size, characters, forms, plan.extra, drawn, built.error)) {
        return built;
      }
      drawn.ligatures = FaceLigaturesOf(ligatures, drawn.fontGlyphs);
      drawn.built.ligatures = drawn.ligatures.ligatures.size();
      drawn.built.ligaturesLeftOut = drawn.ligatures.leftOut;
      KernFace(kerning, size, font.Get()->units_per_EM, drawn);
      drawn.built.kernLookupsLeftOut = kerning.lookupsLeftOut;
      drawn.built.kernAdjustmentsLeftOut = kerning.otherAdjustments;
      const std::string which = std::string(RoleName(file.role)) + " " + std::string(StyleName(file.style)) + " at " +
                                std::to_string(size) + " px";
      if (!drawn.kerning.fits) {
        built.warnings.push_back(which + ": its glyphs fall into " + std::to_string(drawn.kerning.firsts) +
                                 " kerning classes as the first glyph of a pair and " +
                                 std::to_string(drawn.kerning.seconds) +
                                 " as the second, and an image holds at most 255 of each, so the tool builds the "
                                 "face without kerning");
      }
      if (drawn.kerning.clipped > 0) {
        built.warnings.push_back(which + ": " + std::to_string(drawn.kerning.clipped) +
                                 " pairs are kerned by more than the 32 pixels that an image holds, so the tool "
                                 "clamps them to 32 pixels");
      }
      built.faces.push_back(drawn.built);
      faces.push_back(std::move(drawn));
    }
  }
  if (preset.runtimeReading) {
    if (std::ranges::none_of(
            faces, [](const auto& face) { return face.built.role == draw::FaceRole::kUi && face.built.style == 0; })) {
      built.error = "runtime-reading needs a regular interface face";
      return built;
    }
    for (const auto& family : preset.families) {
      if (std::ranges::none_of(preset.faces, [&](const auto& face) {
            return face.role == family.id.kind && face.family == family.id.number && face.style == 0;
          })) {
        built.error = family.name + " needs a regular font file for runtime-reading";
        return built;
      }
    }
  }
  if (!Write(preset.families, faces, outlines, built.image, built.error, preset.runtimeReading)) {
    return built;
  }
  for (const OutlinedFace& outlined : outlines) {
    built.outlines.push_back(outlined.built);
  }
  built.ok = true;
  return built;
}

DrawnLetter DrawWithFreeType(const std::string& fontPath, std::uint32_t codePoint, double size) {
  DrawnLetter drawn;
  const Library library;
  if (!library.Ok()) {
    drawn.error = "the tool cannot initialize FreeType";
    return drawn;
  }
  const Font font(library.Get(), fontPath);
  if (!font.Ok()) {
    drawn.error = fontPath + ": FreeType cannot read it as a font";
    return drawn;
  }
  FT_Face face = font.Get();
  const FT_UInt index = FT_Get_Char_Index(face, codePoint);
  // A size in 64ths of a point, at 72 points per inch: 64ths of a pixel.
  if (index == 0 || FT_Set_Char_Size(face, 0, static_cast<FT_F26Dot6>(std::lround(size * 64.0)), 72, 72) != 0 ||
      FT_Load_Glyph(face, index, FT_LOAD_NO_HINTING | FT_LOAD_NO_BITMAP) != 0 ||
      FT_Render_Glyph(face->glyph, FT_RENDER_MODE_NORMAL) != 0) {
    drawn.error = fontPath + ": FreeType could not render the character";
    return drawn;
  }
  const FT_Bitmap& bitmap = face->glyph->bitmap;
  drawn.width = static_cast<int>(bitmap.width);
  drawn.height = static_cast<int>(bitmap.rows);
  drawn.left = face->glyph->bitmap_left;
  drawn.top = face->glyph->bitmap_top;
  for (unsigned y = 0; y < bitmap.rows; ++y) {
    for (unsigned x = 0; x < bitmap.width; ++x) {
      const unsigned gray = bitmap.buffer[(static_cast<std::ptrdiff_t>(y) * bitmap.pitch) + x];
      drawn.ink.push_back(static_cast<std::uint8_t>(((gray * 3) + 127) / 255));
    }
  }
  drawn.ok = true;
  return drawn;
}

}  // namespace bn::font_tool
