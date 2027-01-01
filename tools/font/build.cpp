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

#include "draw/face_plan.h"
#include "draw/font.h"
#include "draw/kerning_table.h"
#include "draw/outline.h"
#include "font/face_plan.h"
#include "font/kerning.h"
#include "font/ligatures.h"
#include "font/small_capitals.h"
#include "fonts/face_tables.h"
#include "fonts/glyph.h"

namespace bn::font_tool {

namespace {

constexpr std::size_t kOutlineFaceBytes = 36;
constexpr std::size_t kOutlineGlyphBytes = 8;
// Pads `out` with zeros to a multiple of four bytes, and returns its new size.
std::size_t Aligned(std::vector<std::uint8_t>& out) {
  out.resize((out.size() + 3) & ~std::size_t{3}, 0);
  return out.size();
}

// These two classes own FreeType's library and a font loaded with it.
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

// A font file that the preset names after the face's first file, for the same
// role and style. It supplies the glyphs that the first file lacks.
struct Lender {
  FT_Face face = nullptr;
  const FaceFile* file = nullptr;
};

// The font glyph number that the builder records for a glyph from a lender. A
// font numbers its glyphs in 16 bits, so the face's kerning and ligatures,
// which come from its first file, never match this number.
constexpr std::uint32_t kLentGlyph = 0x10000;

// One face at one size. No character maps to glyph 0.
struct DrawnFace {
  std::uint8_t family = 0;
  BuiltFace built;
  std::size_t blankBytes = 0;  // The size of the blank area that all glyphs of a face without bitmaps share
                               // (MeasureFace()).
  std::vector<fonts::Picture> glyphs;
  std::vector<std::uint32_t> codePoints;  // The characters of glyphs 1 and up. Ligature glyphs at the end have none.
  std::vector<std::uint32_t> fontGlyphs;  // The font's number for each glyph, from glyph 0.
  KerningClasses kerning;
  draw::KerningTable::Classes mapped;
  FaceLigatures ligatures;
};

// A glyph's outline in the image's encoding, and its advance width in the
// font's units.
struct OutlinedGlyph {
  std::uint16_t advance = 0;
  std::vector<std::uint8_t> bytes;
};

// One face of outlines, with its glyphs in the order of their code points.
struct OutlinedFace {
  std::uint8_t family = 0;
  BuiltOutlines built;
  std::vector<OutlinedGlyph> glyphs;
  std::vector<std::uint32_t> codePoints;
};

// Appends a number in an outline's encoding: seven bits in each byte, the
// lowest bits first, with the top bit set in every byte except the last.
void PutNumber(std::vector<std::uint8_t>& out, std::uint32_t value) {
  while (value >= 0x80U) {
    out.push_back(static_cast<std::uint8_t>(value | 0x80U));
    value >>= 7U;
  }
  out.push_back(static_cast<std::uint8_t>(value));
}

// Converts a signed number to an unsigned one, so that numbers near zero stay
// short in PutNumber().
std::uint32_t Folded(long value) {
  return value >= 0 ? static_cast<std::uint32_t>(value) * 2U : (static_cast<std::uint32_t>(-value) * 2U) - 1U;
}

// Encodes FreeType's outline of a glyph for draw::OutlineReader. Returns false
// if the outline has too many points, a point too far out, or too many bytes
// for an image.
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

// Returns the height of a character's outline above the baseline, in the font's
// units, or 0 if the font has no outline of the character.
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

// Reads the metrics of `face`, and its outlines of `characters`, in the font's
// units. Returns false if the font's glyphs are not outlines.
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

// Returns the font's table with this four-letter tag, or nothing if the font
// has none.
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

// Returns the font's glyph numbers for `characters`, in the order of the
// characters, without those that the font lacks. Appends the characters that it
// has to `covered`.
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

// Reads the font's kerning of `glyphs`, which must be sorted and unique.
FontKerning KerningOf(FT_Face face, const std::vector<std::uint16_t>& glyphs) {
  return ReadKerning(FontTable(face, 'G', 'P', 'O', 'S'), FontTable(face, 'G', 'D', 'E', 'F'), glyphs);
}

// Converts the font's kerning to the classes and the table of the face `drawn`
// at `size`.
void KernFace(const FontKerning& kerning, std::uint16_t size, std::uint32_t unitsToTheEm, DrawnFace& drawn) {
  const std::vector<FacePair> pairs = FacePairsOf(kerning, drawn.fontGlyphs, size, unitsToTheEm);
  drawn.kerning = MakeKerningClasses(drawn.glyphs.size(), pairs);
  drawn.built.kernedPairs = drawn.kerning.pairs;
  drawn.built.kernFirsts = drawn.kerning.firsts;
  drawn.built.kernSeconds = drawn.kerning.seconds;
  drawn.built.kerned = drawn.kerning.fits && drawn.kerning.pairs > 0;
}

// Draws glyph `index` of `face`, whose size the caller has set. On failure,
// returns false and sets `error`.
bool Draw(FT_Face face, FT_UInt index, bool lineUpStems, fonts::Picture& picture, fonts::GlyphWork& work,
          std::string& error) {
  switch (fonts::DrawGlyph(face, index, lineUpStems, picture, work)) {
    case fonts::DrawStatus::kDrawn:
      return true;
    case fonts::DrawStatus::kNotLoaded:
      error = "FreeType could not load glyph " + std::to_string(index);
      return false;
    case fonts::DrawStatus::kNotRendered:
      error = "FreeType could not render glyph " + std::to_string(index);
      return false;
    case fonts::DrawStatus::kNotGray:
      error = "FreeType did not render glyph " + std::to_string(index) + " in grays (is it a bitmap font?)";
      return false;
    case fonts::DrawStatus::kTooLarge:
      error = "glyph " + std::to_string(index) + " is too large for a record at this size";
      return false;
  }
  return false;
}

struct FacePlan {
  FontLigatures ligatures;
  std::vector<std::uint16_t> extra;   // Ligature glyphs that no requested character maps to.
  std::vector<std::uint16_t> glyphs;  // All requested glyphs and the extra glyphs, sorted and unique.
};

// A character that the image adds for a small capital or an old-style figure,
// and the font's glyph for it.
using GlyphOf = std::pair<std::uint32_t, std::uint16_t>;

// Draws one face of the preset at one size. The glyphs of `characters` and
// `forms` follow glyph 0, in the order of their code points, and then come the
// ligature glyphs in `others`. `forms` must be in that order too. If `face`
// lacks a character, the first of `lenders` that has the character supplies it.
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
  drawn.built = BuiltFace{fonts::FaceMetrics(face, {{file.role, file.family}, file.style}, size)};
  // An italic face's stems slant, so they cannot line up with columns of
  // pixels.
  const bool lineUpStems = (file.style & draw::kItalic) == 0;
  fonts::GlyphWork work;
  fonts::Picture missing;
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
    fonts::Picture picture;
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
  // Finds the first lender that has `codePoint`, and sets `index` to its glyph.
  // Returns null if none has it.
  const auto lenderOf = [&](std::uint32_t codePoint, FT_UInt& index) -> const Lender* {
    for (const Lender& lender : lenders) {
      index = FT_Get_Char_Index(lender.face, codePoint);
      if (index != 0) {
        return &lender;
      }
    }
    return nullptr;
  };
  // Insert the small capitals and old-style figures among the other characters,
  // in the order of their code points. Leave out a glyph that the font itself
  // has at such a code point.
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
  // Ligature glyphs that no requested character maps to.
  for (const std::uint16_t index : others) {
    fonts::Picture picture;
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

// Returns the glyphs that the font substitutes under `feature` for the
// characters `from` to `to`, each with the character that the image stores it
// as: `first` for `from`, and so on. Skips characters that are not in
// `characters` or that the font lacks. `what` names the glyphs in a warning
// about a damaged table.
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

// Sorts the ranges, and merges those that touch or overlap.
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

std::string Unreadable(const FaceFile& file) {
  return file.path + ": FreeType cannot read it as a font (named on line " + std::to_string(file.line) + ")";
}

// Appends one face of outlines to the image, and fills in its record, which
// begins at `record`.
void WriteOutlines(OutlinedFace& face, std::size_t record, std::vector<std::uint8_t>& image) {
  std::vector<std::pair<std::uint32_t, std::uint32_t>> ranges;  // The first code point, and the count.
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
    image.resize(at + fonts::kRangeBytes, 0);
    fonts::Put32(image, at, first);
    fonts::Put32(image, at + 4, count);
    fonts::Put32(image, at + 8, glyph);
    glyph += count;
  }
  const std::size_t glyphsAt = Aligned(image);
  image.resize(glyphsAt + (face.glyphs.size() * kOutlineGlyphBytes), 0);
  std::vector<std::uint8_t> outlines;
  for (std::size_t g = 0; g < face.glyphs.size(); ++g) {
    const OutlinedGlyph& outlined = face.glyphs[g];
    const std::size_t at = glyphsAt + (g * kOutlineGlyphBytes);
    fonts::Put16(image, at, outlined.advance);
    fonts::Put16(image, at + 2, static_cast<std::uint32_t>(outlined.bytes.size()));
    fonts::Put32(image, at + 4, static_cast<std::uint32_t>(outlines.size()));
    outlines.insert(outlines.end(), outlined.bytes.begin(), outlined.bytes.end());
  }
  const std::size_t outlinesAt = image.size();
  image.insert(image.end(), outlines.begin(), outlines.end());
  face.built.outlineBytes = outlines.size();
  image[record] = std::to_underlying(face.built.role);
  image[record + 1] = face.built.style;
  fonts::Put16(image, record + 2, face.built.units);
  fonts::Put16(image, record + 4, static_cast<std::uint16_t>(face.built.ascent));
  fonts::Put16(image, record + 6, static_cast<std::uint16_t>(face.built.descent));
  fonts::Put16(image, record + 8, face.built.capHeight);
  fonts::Put16(image, record + 10, face.built.xHeight);
  fonts::Put32(image, record + 12, static_cast<std::uint32_t>(ranges.size()));
  fonts::Put32(image, record + 16, static_cast<std::uint32_t>(rangesAt));
  fonts::Put32(image, record + 20, static_cast<std::uint32_t>(face.glyphs.size()));
  fonts::Put32(image, record + 24, static_cast<std::uint32_t>(glyphsAt));
  fonts::Put32(image, record + 28, static_cast<std::uint32_t>(outlinesAt));
  fonts::Put32(image, record + 32, static_cast<std::uint32_t>(outlines.size()));
}

// Writes the faces, and then the faces of outlines, into an image.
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
  // The records come first: those of the faces, of the faces of outlines, and
  // of the faces' underlines and strike-outs.
  const std::size_t linesAt =
      fonts::kHeaderBytes + (faces.size() * fonts::kFaceBytes) + (outlines.size() * kOutlineFaceBytes);
  const std::size_t checksumAt = linesAt + (faces.size() * fonts::kLinesBytes);
  image.assign(checksumAt + 4, 0);
  fonts::PutHeader(image, faces.size(), outlines.size());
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
    const std::size_t lines = linesAt + (i * fonts::kLinesBytes);
    std::vector<fonts::Range> ranges;
    fonts::Ranges(
        face.codePoints.size() + 1, [&](std::size_t g) { return face.codePoints[g - 1]; },
        [&](fonts::Range range) { ranges.push_back(range); });
    const bool mapped = !face.mapped.firstOf.empty();
    const fonts::FaceTables tables{ranges,
                                   face.ligatures.ligatures,
                                   mapped ? face.mapped.firstOf : std::span(face.kerning.firstOf),
                                   mapped ? face.mapped.secondOf : std::span(face.kerning.secondOf),
                                   !face.built.kerned ? std::span<const std::byte>{}
                                   : mapped           ? std::as_bytes(face.mapped.table)
                                                      : std::as_bytes(std::span(face.kerning.table)),
                                   face.kerning.firsts,
                                   face.kerning.seconds};
    const fonts::FaceLayout layout(Aligned(image), tables, face.glyphs);
    image.resize(layout.picturesAt, 0);
    layout.Put(image, fonts::kHeaderBytes + i * fonts::kFaceBytes, lines, face.built, tables, face.glyphs,
               face.blankBytes);
    for (const fonts::Picture& drawn : face.glyphs) {
      image.insert(image.end(), drawn.bytes.begin(), drawn.bytes.end());
    }
    image.resize(image.size() + face.blankBytes, 0);
  }
  for (std::size_t i = 0; i < outlines.size(); ++i) {
    WriteOutlines(outlines[i], fonts::kHeaderBytes + (faces.size() * fonts::kFaceBytes) + (i * kOutlineFaceBytes),
                  image);
  }
  if (image.size() > std::numeric_limits<std::uint32_t>::max()) {
    error = "the image would be larger than 4 GB";
    return false;
  }
  fonts::Put32(image, 8, static_cast<std::uint32_t>(image.size()));
  fonts::Put32(image, checksumAt, fonts::LayoutChecksum(image, faces.size(), checksumAt));
  return true;
}

// Reads the ligatures that the font forms of `glyphs`, and adds the ligature
// glyphs to the plan. `glyphs` can be in any order, and can contain duplicates.
// It must already include small capitals and old-style figures.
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
  // Add these forms before the plan numbers its glyphs and reads ligatures and
  // kerning. If the font itself maps one of their code points, the requested
  // form replaces the font's glyph.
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
  drawn.built = BuiltFace{fonts::FaceMetrics(face, {{file.role, file.family}, file.style}, size)};
  fonts::GlyphWork work;
  result.measured = 0;
  const bool canonical = selected.size() == plan.Glyphs() && std::ranges::is_sorted(selected);
  std::map<std::uint32_t, std::uint16_t> local;
  drawn.glyphs.resize(selected.size());
  drawn.fontGlyphs.reserve(selected.size());
  for (std::size_t i = 0; i < selected.size(); ++i) {
    const auto full = selected[i];
    const auto number = plan.FontGlyph(full);
    drawn.fontGlyphs.push_back(number);
    // An image's ligature records have room for 16-bit glyph numbers only.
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
      if (fonts::MeasureGlyph(face, number, (file.style & draw::kItalic) == 0, glyph, work) !=
          fonts::DrawStatus::kDrawn) {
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
    // The layout code uses a glyph's bounds to tell a space from ink, so each
    // glyph keeps its real bounds. The pixels do not matter, so all glyphs can
    // share one blank area.
    drawn.blankBytes = std::max(drawn.blankBytes, draw::PictureBytes(glyph.width, glyph.height));
  }
  // Take the ligatures from the full plan, in its order, so that the selection
  // forms the same ligatures as a complete face.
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
    // If the complete face has too many classes for an image, the image has no
    // kerning for it. A small selection must then have no kerning either. Few
    // fonts need this count at the chosen size, because FitsAtEverySize() is
    // true for most.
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

  // The firmware replaces a missing style with the nearest style of the role.
  // Warn only about the serif and the sans. A monospace family usually has only
  // regular and bold, and the fallback only regular.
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

  // Group the files by face, and keep the preset's order within a face, because
  // the first file is the face's own font.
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
    // Read the ligatures and the kerning once, in the font's glyph numbers and
    // units, and convert them for each size below.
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
  // The size is in 64ths of a point. At 72 dots per inch, a point is a pixel.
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
