#include "font/build.h"

#include <ft2build.h>  // IWYU pragma: keep (it defines FT_FREETYPE_H and the names like it)
#include FT_FREETYPE_H
#include FT_OUTLINE_H
#include FT_TRUETYPE_TABLES_H

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <map>
#include <memory>
#include <span>
#include <tuple>
#include <utility>

#include "core/checksum.h"
#include "core/endian.h"
#include "draw/font.h"
#include "draw/kerning_table.h"
#include "draw/outline.h"
#include "font/face_plan.h"
#include "font/glyph.h"
#include "font/kerning.h"
#include "font/ligatures.h"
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
void Put16(std::vector<std::uint8_t>& out, std::size_t at, std::uint32_t value) {
  core::StoreLe16(out, at, static_cast<std::uint16_t>(value));
}
void Put32(std::vector<std::uint8_t>& out, std::size_t at, std::uint32_t value) { core::StoreLe32(out, at, value); }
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

// A glyph in a growing face can be a ligature with no assigned character.
constexpr std::uint32_t kUnencoded = UINT32_MAX;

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

// The glyphs that the font `face` substitutes under `feature` for the
// characters `from` to `to` (a to z for small capitals, 0 to 9 for old-style
// figures), paired with the characters that the image draws them as, `first`
// and those after it (font/small_capitals.h). Only the characters that are in
// `characters` and that the font has are included. A table that is cut short
// adds a warning to `warnings`, which names the table as one of `what`.
std::vector<GlyphOf> FormsOf(FT_Face face, const FaceFile& file, const std::vector<CodePoints>& characters,
                             std::uint32_t feature, std::uint32_t from, std::uint32_t to, std::uint32_t first,
                             const std::string& what, std::vector<std::string>& warnings);

void FaceMetrics(FT_Face face, const FaceFile& file, std::uint16_t size, DrawnFace& drawn) {
  const FT_Size_Metrics& metrics = face->size->metrics;
  drawn.built = BuiltFace{.role = file.role,
                          .style = file.style,
                          .size = size,
                          .ascent = static_cast<std::int16_t>((metrics.ascender + 63) / 64),
                          .descent = static_cast<std::int16_t>((-metrics.descender + 63) / 64),
                          .lineHeight = static_cast<std::uint16_t>((metrics.height + 32) / 64)};
  LinesOf(face, size, drawn.built);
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
  FaceMetrics(face, file, size, drawn);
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

std::vector<GlyphOf> FormsOf(FT_Face face, const FaceFile& file, const std::vector<CodePoints>& characters,
                             std::uint32_t feature, std::uint32_t from, std::uint32_t to, std::uint32_t first,
                             const std::string& what, std::vector<std::string>& warnings) {
  std::vector<std::uint32_t> letters;
  std::vector<std::uint16_t> glyphs;
  for (std::uint32_t letter = from; letter <= to; ++letter) {
    const bool drawn = std::any_of(characters.begin(), characters.end(), [letter](const CodePoints& range) {
      return range.first <= letter && letter <= range.second;
    });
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

// The ranges of `characters`, sorted and merged so that each code point
// appears once.
std::vector<CodePoints> InOrder(std::vector<CodePoints> characters) {
  std::sort(characters.begin(), characters.end());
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

// Writes the faces into an image, followed by the faces of outlines.
bool Write(std::span<const NamedFamily> families, const std::vector<DrawnFace>& faces,
           std::vector<OutlinedFace>& outlines, std::vector<std::uint8_t>& image, std::string& error) {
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
  image[0] = 'B';
  image[1] = 'N';
  image[2] = 'F';
  image[3] = 'N';
  image[4] = kVersion;
  image[5] = draw::kFontLayoutChecksum;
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
      image.push_back(std::to_underlying(family.id.kind));
      image.push_back(static_cast<std::uint8_t>(family.name.size()));
      image.insert(image.end(), family.name.begin(), family.name.end());
      image.resize(at + draw::kFamilyRecordBytes, 0);
    }
  }
  Put16(image, 6, static_cast<std::uint32_t>(faces.size()));
  Put16(image, 12, static_cast<std::uint32_t>(outlines.size()));
  Put16(image, 14, static_cast<std::uint32_t>(faces.size()));
  for (std::size_t i = 0; i < faces.size(); ++i) {
    const DrawnFace& face = faces[i];
    const std::size_t lines = linesAt + (i * kLinesBytes);
    Put16(image, lines, static_cast<std::uint16_t>(face.built.underline));
    Put16(image, lines + 2, face.built.underlineThickness);
    Put16(image, lines + 4, static_cast<std::uint16_t>(face.built.strikeout));
    Put16(image, lines + 6, face.built.strikeoutThickness);
    // The ranges: runs of consecutive code points whose glyphs are also
    // consecutive.
    struct Range {
      std::uint32_t first;
      std::uint32_t count;
      std::uint32_t glyph;
    };
    std::vector<Range> ranges;
    for (std::size_t c = 0; c < face.codePoints.size(); ++c) {
      const auto codePoint = face.codePoints[c];
      if (codePoint == kUnencoded) {
        continue;
      }
      const auto glyph = static_cast<std::uint32_t>(c + 1);
      if (!ranges.empty() && ranges.back().first + ranges.back().count == codePoint &&
          ranges.back().glyph + ranges.back().count == glyph) {
        ++ranges.back().count;
      } else {
        ranges.push_back({codePoint, 1, glyph});
      }
    }
    // The lookup table is sorted even when a later paragraph adds an
    // earlier character. The glyph numbers themselves never move.
    std::ranges::sort(ranges, {}, &Range::first);
    const std::size_t rangesAt = Aligned(image);
    for (const auto& [first, count, glyph] : ranges) {
      const std::size_t at = image.size();
      image.resize(at + kRangeBytes, 0);
      Put32(image, at, first);
      Put32(image, at + 4, count);
      Put32(image, at + 8, glyph);
    }
    // A face stores its glyphs' moves only if one of them moved, so that an
    // italic face, or a face of a font whose letters all have one width, uses
    // no space for them.
    const bool moves = std::ranges::any_of(
        face.glyphs, [](const Picture& drawn) { return drawn.leftMoved != 0 || drawn.rightMoved != 0; });
    const std::size_t each = moves ? kMovedGlyphBytes : kGlyphBytes;
    const std::size_t glyphsAt = Aligned(image);
    image.resize(glyphsAt + (face.glyphs.size() * each), 0);
    const bool kerned = face.built.kerned;
    const auto firstOf = face.mapped.firstOf.empty() ? std::span(face.kerning.firstOf) : face.mapped.firstOf;
    const auto secondOf = face.mapped.secondOf.empty() ? std::span(face.kerning.secondOf) : face.mapped.secondOf;
    std::size_t picture = 0;
    for (std::size_t g = 0; g < face.glyphs.size(); ++g) {
      const Picture& drawn = face.glyphs[g];
      const std::size_t at = glyphsAt + (g * each);
      Put16(image, at, drawn.advance);
      image[at + 2] = drawn.width;
      image[at + 3] = drawn.height;
      image[at + 4] = static_cast<std::uint8_t>(drawn.left);
      image[at + 5] = static_cast<std::uint8_t>(drawn.top);
      image[at + 6] = kerned ? firstOf[g] : 0;
      image[at + 7] = kerned ? secondOf[g] : 0;
      Put32(image, at + 8, static_cast<std::uint32_t>(picture));
      if (moves) {
        image[at + 12] = static_cast<std::uint8_t>(drawn.leftMoved);
        image[at + 13] = static_cast<std::uint8_t>(drawn.rightMoved);
      }
      picture += drawn.bytes.size();
    }
    // The kerning table lies between the glyphs' records and their pictures,
    // so that it does not make the face's range of the image any longer.
    const std::size_t kerningAt = image.size();
    if (!face.mapped.table.empty()) {
      image.insert(image.end(), face.mapped.table.begin(), face.mapped.table.end());
    } else if (kerned) {
      for (const std::int8_t quarters : face.kerning.table) {
        image.push_back(static_cast<std::uint8_t>(quarters));
      }
    }
    // The ligatures follow it, for the same reason.
    const std::size_t ligaturesAt = image.size();
    for (const FaceLigature& ligature : face.ligatures.ligatures) {
      const std::size_t at = image.size();
      image.resize(at + kLigatureBytes, 0);
      Put16(image, at, ligature.first);
      Put16(image, at + 2, ligature.second);
      Put16(image, at + 4, ligature.third);
      Put16(image, at + 6, ligature.glyph);
    }
    const std::size_t picturesAt = image.size();
    for (const Picture& drawn : face.glyphs) {
      image.insert(image.end(), drawn.bytes.begin(), drawn.bytes.end());
    }
    if (face.blankBytes != 0) {
      image.resize(image.size() + face.blankBytes, 0);
      picture = face.blankBytes;
    }
    const std::size_t record = kHeaderBytes + (i * kFaceBytes);
    image[record] = std::to_underlying(face.built.role);
    image[record + 1] = face.built.style;
    Put16(image, record + 2, face.built.size);
    Put16(image, record + 4, static_cast<std::uint16_t>(face.built.ascent));
    Put16(image, record + 6, static_cast<std::uint16_t>(face.built.descent));
    Put16(image, record + 8, face.built.lineHeight);
    Put16(image, record + 10, face.built.xHeight);
    Put32(image, record + 12, static_cast<std::uint32_t>(ranges.size()));
    Put32(image, record + 16, static_cast<std::uint32_t>(rangesAt));
    Put32(image, record + 20, static_cast<std::uint32_t>(face.glyphs.size()));
    Put32(image, record + 24, static_cast<std::uint32_t>(glyphsAt));
    Put32(image, record + 28, static_cast<std::uint32_t>(picturesAt));
    Put32(image, record + 32, static_cast<std::uint32_t>(picture));
    if (kerned) {
      Put32(image, record + 36, static_cast<std::uint32_t>(kerningAt));
      image[record + 40] = static_cast<std::uint8_t>(face.kerning.firsts);
      image[record + 41] = static_cast<std::uint8_t>(face.kerning.seconds);
    }
    if (!face.ligatures.ligatures.empty()) {
      image[record + 42] = static_cast<std::uint8_t>(face.ligatures.ligatures.size());
      Put32(image, record + 44, static_cast<std::uint32_t>(ligaturesAt));
    }
    image[record + 43] = moves ? 1 : 0;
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
  std::sort(glyphs.begin(), glyphs.end());
  glyphs.erase(std::unique(glyphs.begin(), glyphs.end()), glyphs.end());
  FacePlan plan;
  plan.ligatures = ReadLigatures(FontTable(face, 'G', 'S', 'U', 'B'), glyphs);
  for (const auto glyph : LigatureGlyphs(plan.ligatures)) {
    if (!std::binary_search(glyphs.begin(), glyphs.end(), glyph)) {
      plan.extra.push_back(glyph);
    }
  }
  glyphs.insert(glyphs.end(), plan.extra.begin(), plan.extra.end());
  std::sort(glyphs.begin(), glyphs.end());
  plan.glyphs = std::move(glyphs);
  return plan;
}

}  // namespace

MeasurementPlan PlanMeasurements(FT_Face face, std::span<const CodePoints> ranges, KerningSource source) {
  MeasurementPlan plan;
  auto glyphs = GlyphsFor(face, ranges, &plan.characters);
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
  FaceMetrics(face, file, size, drawn);
  GlyphWork work;
  result.measured = 0;
  const bool canonical = selected.size() == plan.fontGlyphs.size() && std::ranges::is_sorted(selected);
  std::map<std::uint32_t, std::uint16_t> local;
  drawn.glyphs.resize(selected.size());
  drawn.fontGlyphs.reserve(selected.size());
  for (std::size_t i = 0; i < selected.size(); ++i) {
    const auto full = selected[i];
    const auto number = plan.fontGlyphs[full];
    drawn.fontGlyphs.push_back(number);
    // The image's ligature records can only name the first 65536 glyphs.
    if (!canonical && i <= UINT16_MAX && !plan.ligatures.ligatures.empty()) {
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
      const auto code = full <= plan.characters.size() ? plan.characters[full - 1] : kUnencoded;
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
  if (canonical) {
    drawn.ligatures = plan.ligatures;
  } else {
    for (const auto& row : plan.ligatures.ligatures) {
      const auto first = local.find(row.first);
      const auto second = local.find(row.second);
      const auto third = local.find(row.third);
      const auto glyph = local.find(row.glyph);
      if (first != local.end() && second != local.end() && third != local.end() && glyph != local.end()) {
        drawn.ligatures.ligatures.push_back({first->second, second->second, third->second, glyph->second});
      }
    }
  }
  if (plan.mapped.IsOpen()) {
    if (!plan.mapped.Prepare(drawn.fontGlyphs, size, plan.work, drawn.mapped)) {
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
      const bool given = std::any_of(preset.faces.begin(), preset.faces.end(), [&](const FaceFile& face) {
        return face.role == named.role && face.family == named.family && face.style == style;
      });
      if (!given) {
        built.warnings.push_back(std::string(RoleName(named.role)) + " " + std::string(StyleName(style)) +
                                 " is not named: the firmware draws the nearest style the role has in its place");
      }
    }
  }
  if (std::none_of(preset.faces.begin(), preset.faces.end(), [](const FaceFile& face) { return face.style == 0; })) {
    built.warnings.push_back("no role has a regular face");
  }

  // Sorted by role, family and style, with the files of one face kept in the order
  // the preset names them. The first is the face's font, and the files after
  // it supply the glyphs it lacks.
  std::vector<FaceFile> files = preset.faces;
  std::stable_sort(files.begin(), files.end(), [](const FaceFile& a, const FaceFile& b) {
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
    // A monospace face has no outlines, because a drop cap is never drawn in
    // one.
    if (!outlineCharacters.empty() && file.role != draw::FaceRole::kMono) {
      OutlinedFace outlined;
      outlined.family = file.family;
      if (OutlinesOf(font.Get(), file, outlineCharacters, outlined)) {
        outlines.push_back(std::move(outlined));
      } else {
        built.warnings.push_back(file.path + ": its glyphs are not outlines, so the image has no outlines for " +
                                 std::string(RoleName(file.role)) + " " + std::string(StyleName(file.style)));
      }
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
      if (preset.oldstyleFigures) {
        forms = FormsOf(font.Get(), file, characters, kOldstyleFiguresFeature, '0', '9', kFirstOldstyleFigure,
                        "old-style figures", built.warnings);
      }
      if (preset.smallCapitals) {
        const std::vector<GlyphOf> small = FormsOf(font.Get(), file, characters, kSmallCapitalsFeature, 'a', 'z',
                                                   kFirstSmallCapital, "small capitals", built.warnings);
        forms.insert(forms.end(), small.begin(), small.end());
      }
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
    for (const std::uint16_t size : preset.sizes) {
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
  if (!Write(preset.families, faces, outlines, built.image, built.error)) {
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
