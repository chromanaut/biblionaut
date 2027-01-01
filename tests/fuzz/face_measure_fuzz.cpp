// The fuzz target for layout::FaceMeasure and layout::GlyphRun
// (layout/face_measure.h). FaceMeasure measures a book's text in the faces of a
// fonts image, and GlyphRun returns the text's glyphs.
//
// The input:
//
//   byte 0   bits 0 and 1: the style of the text: the serif, its italic, a
//                          style without its own face, or the last style number
//                          before those that represent a picture
//                          (layout/paragraph_setter.h)
//            bit 2:        omit the fallback face
//            bit 3:        draw the style in small capitals
//            bit 4:        draw the style with old-style figures
//            bits 5 to 7:  the style's letter spacing (kSpacings)
//
//   then the text. The target cuts the text into pieces at each zero byte. It
//   drops text past kMostText bytes. It also ignores cuts past kMostPieces, the
//   most pieces that ParagraphSetter requests at once.
//
// The target always builds the same faces (Faces()):
//
//   - A serif that kerns and forms ligatures. Two of the ligatures have the
//     same letters in reverse order, so the glyphs after a cut may never match
//     those of the whole text again. It has small capitals of a to h, and
//     old-style figures of 0 to 4, and kerns some of them.
//   - An italic with fewer ligatures, no small capitals, and one capital, J.
//   - A fallback face with letters that the other two lack, a wider blank
//     space, and a mark with no advance. The measure must not use its small
//     capital of i for an i, or its old-style figure of 5 for a 5. For a k in
//     small capitals, the measure uses its capital K in the italic, but never
//     in the serif, which has small capitals.
//
//   The serif and the fallback face also each have a glyph for a character that
//   the measure must never draw.
//
// The target computes a second, simple layout of the text from its own
// description of the faces (Setting). For any input, it checks:
//
//   - GlyphRun returns the glyphs of the simple layout, and each glyph
//     represents the same bytes. In that layout:
//       - The glyphs cover every byte once.
//       - A ligature never includes a character that is not drawn, or letters
//         from two faces. Text with letter spacing has no ligatures.
//       - A character that is never drawn has no glyph, even if a face has one
//         for it.
//       - With small capitals, a lowercase letter becomes the small capital in
//         the style's own face. If that face has no small capitals at all, the
//         letter becomes the capital in that face, or else in the fallback
//         face. Otherwise it stays as written.
//       - With old-style figures, a figure becomes the old-style figure in the
//         style's own face, or else stays as written.
//   - For each piece, the simple layout gives the same width, the same width of
//     a hyphen after it, and the same added width if a line ends after it. It
//     computes them from three texts that it lays out separately: the text
//     after the cut, the text before the cut followed by a hyphen, and the text
//     before the cut followed by nothing. After a cut inside a ligature, it
//     compares at most FaceMeasure::kMostGlyphsApart glyphs, as the measure
//     does.
//   - Letter spacing follows each glyph and the hyphen, except before a mark
//     with no advance and between two blank glyphs. The pen never moves back.
//   - Every width is a whole number of pixels, and Measure() writes nothing
//     past the pieces. The widths and the hyphens are the same if the caller
//     does not request the widths of line ends.
//   - If every cut is between two glyphs, the widths of the pieces add up to
//     the width of the whole text.
//   - In a style that represents a picture, a piece has one picture for each
//     byte that does not continue a character. The piece is as wide as its
//     pictures, up to FaceMeasure::kMostPixels, and hyphens and line ends add
//     no width. Byte 0 sets the width of a picture.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/utf8.h"
#include "draw/font.h"
#include "font_image.h"
#include "fuzz_support.h"
#include "layout/face_measure.h"
#include "layout/paragraph_setter.h"

namespace {

using bn::draw::FontImage;
using bn::layout::FaceMeasure;
using bn::layout::GlyphRun;
using bn::test::Block;
using bn::test::ImageFace;

constexpr std::size_t kMostText = 255;
constexpr std::size_t kMostPieces = 64;
constexpr std::uint32_t kHyphen = 0x2010;
constexpr std::uint32_t kHyphenMinus = '-';
constexpr std::uint32_t kReplacement = 0xFFFD;
constexpr std::uint32_t kNoBreakSpace = 0xA0;
constexpr std::uint32_t kEnSpace = 0x2002;
constexpr std::uint32_t kAcute = 0x301;

// The letter spacing, in pixels, that byte 0 selects.
constexpr std::array<std::int16_t, 8> kSpacings = {0, 1, 4, 30, -1, -6, -13, -500};

// Returns the serif, its italic, and the fallback face.
std::vector<ImageFace> Faces() {
  ImageFace serif = bn::test::EmptyFace(0, 0);
  ImageFace italic = bn::test::EmptyFace(0, bn::draw::kItalic);
  for (std::uint32_t letter = 'a'; letter <= 'z'; ++letter) {
    serif.glyphs[letter] = Block(static_cast<std::uint16_t>(40 + letter - 'a'), 8, 10);
    italic.glyphs[letter] = Block(static_cast<std::uint16_t>(50 + letter - 'a'), 8, 10);
  }
  serif.glyphs['-'] = Block(24, 5, 2);
  serif.glyphs[kHyphen] = Block(26, 5, 2);
  serif.glyphs[kReplacement] = Block(60, 10, 12);
  serif.glyphs[0xFB01] = Block(80, 16, 10);
  serif.glyphs[0xFB02] = Block(84, 16, 10);
  serif.missing = Block(36, 8, 12);
  // Some fonts have a glyph for the word joiner. The fallback face has a glyph
  // for a variation selector. The measure must draw neither glyph.
  serif.glyphs[0x2060] = Block(33, 4, 4);
  // The ligatures ffi, ff, ab (narrower than a b), ba (wider than a b, a hyphen,
  // and an a), and aaa.
  serif.extras = {Block(110, 24, 10), Block(78, 16, 10), Block(30, 6, 10), Block(160, 20, 10), Block(50, 10, 10)};
  serif.ligatures = {{.letters = {'f', 'f', 'i'}, .extra = 0}, {.letters = {'f', 'i'}, .glyph = 0xFB01},
                     {.letters = {'f', 'f'}, .extra = 1},      {.letters = {'f', 'l'}, .glyph = 0xFB02},
                     {.letters = {'a', 'a', 'a'}, .extra = 4}, {.letters = {'a', 'b'}, .extra = 2},
                     {.letters = {'b', 'a'}, .extra = 3}};
  serif.kerning[{'q', 'u'}] = -2;
  serif.kerning[{'k', 'z'}] = -1;
  serif.kerning[{'z', 'k'}] = 6;
  serif.kerning[{'k', 'k'}] = -60;
  serif.kerning[{0xFB01, 'c'}] = -4;
  serif.kerning[{'c', 0xFB01}] = 3;
  serif.kerning[{'f', kHyphen}] = -6;
  serif.kerning[{'b', kHyphen}] = 5;
  serif.kerning[{'a', 'a'}] = -3;
  for (std::uint32_t small = 0; small < 8; ++small) {
    serif.glyphs[bn::draw::kFirstSmallCapital + small] = Block(static_cast<std::uint16_t>(56 + small), 9, 9);
  }
  serif.kerning[{bn::draw::kFirstSmallCapital, bn::draw::kFirstSmallCapital + 1}] = -5;
  serif.kerning[{bn::draw::kFirstSmallCapital + 1, bn::draw::kFirstSmallCapital}] = 3;
  serif.kerning[{bn::draw::kFirstSmallCapital + 2, bn::draw::kFirstSmallCapital + 2}] = -2;
  for (std::uint32_t figure = 0; figure < 10; ++figure) {
    serif.glyphs['0' + figure] = Block(static_cast<std::uint16_t>(40 + figure), 8, 10);
  }
  for (std::uint32_t figure = 0; figure < 5; ++figure) {
    serif.glyphs[bn::draw::kFirstOldstyleFigure + figure] = Block(static_cast<std::uint16_t>(30 + figure), 7, 7);
  }
  serif.kerning[{bn::draw::kFirstOldstyleFigure + 1, bn::draw::kFirstOldstyleFigure + 1}] = -4;
  serif.kerning[{'1', '1'}] = -1;
  serif.glyphs[kNoBreakSpace] = bn::test::Blank(22);
  serif.kerning[{kNoBreakSpace, 'a'}] = -6;
  italic.glyphs[kNoBreakSpace] = bn::test::Blank(26);
  italic.glyphs['-'] = Block(28, 5, 2);
  italic.missing = Block(38, 8, 12);
  italic.extras = {Block(90, 16, 10)};
  italic.ligatures = {{.letters = {'f', 'i'}, .extra = 0}};
  italic.kerning[{'k', 'z'}] = -9;
  italic.kerning[{'f', '-'}] = -7;
  italic.glyphs['J'] = Block(46, 8, 11);
  italic.kerning[{'J', 'a'}] = -3;
  ImageFace fallback = bn::test::EmptyFace(3, 0);
  fallback.glyphs['a'] = Block(99, 8, 10);  // Never used, because the other faces have one.
  fallback.glyphs[0x3B1] = Block(45, 8, 10);
  fallback.glyphs[0x3B3] = Block(48, 8, 10);
  fallback.glyphs[0x3B4] = Block(44, 8, 10);
  fallback.glyphs[0x3B5] = Block(44, 8, 10);
  fallback.glyphs[0xFE0E] = Block(37, 4, 4);
  fallback.glyphs[bn::draw::kFirstSmallCapital + ('i' - 'a')] = Block(64, 9, 9);
  fallback.glyphs['K'] = Block(52, 9, 11);
  fallback.glyphs[bn::draw::kFirstOldstyleFigure + 5] = Block(33, 7, 7);
  fallback.extras = {Block(70, 14, 10)};
  fallback.ligatures = {{.letters = {0x3B4, 0x3B5}, .extra = 0}};
  fallback.kerning[{0x3B1, 0x3B3}] = -8;
  fallback.glyphs[kEnSpace] = bn::test::Blank(40);
  fallback.glyphs[kAcute] = Block(0, 3, 3);
  return {serif, italic, fallback};
}

// Returns whether a character has Unicode's property
// Default_Ignorable_Code_Point, which means that the measure must never draw
// it. This second list of these characters shares no code with the measure.
bool NeverDrawn(std::uint32_t codePoint) {
  switch (codePoint) {
    case 0x00AD:
    case 0x034F:
    case 0x061C:
    case 0x115F:
    case 0x1160:
    case 0x17B4:
    case 0x17B5:
    case 0x3164:
    case 0xFEFF:
    case 0xFFA0:
      return true;
    default:
      break;
  }
  const auto within = [codePoint](std::uint32_t first, std::uint32_t count) {
    return codePoint >= first && codePoint - first < count;
  };
  return within(0x180B, 5) || within(0x200B, 5) || within(0x202A, 5) || within(0x2060, 16) || within(0xFE00, 16) ||
         within(0xFFF0, 9) || within(0x1BCA0, 4) || within(0x1D173, 8) || within(0xE0000, 4096);
}

// A glyph of the simple layout: the glyph of a character, one of the face's
// extra glyphs, or the face's glyph for a missing character.
struct Plain {
  const ImageFace* face = nullptr;  // Null for a character that is not drawn.
  std::uint32_t code = 0;           // The character whose glyph it is, if any.
  int extra = -1;                   // The index of the extra glyph, or -1.
  bool lacking = false;             // Whether it is the glyph for a missing character.
  std::size_t begin = 0;            // The bytes of the text that it represents.
  std::size_t end = 0;

  bool Drawn() const { return face != nullptr; }
  bool OfACharacter() const { return Drawn() && extra < 0 && !lacking; }
  const bn::test::ImageGlyph& Glyph() const {
    if (lacking) {
      return face->missing;
    }
    return extra >= 0 ? face->extras[static_cast<std::size_t>(extra)] : face->glyphs.at(code);
  }
  std::uint32_t Advance() const { return Glyph().advance; }
  bool Blank() const { return Glyph().ink.empty(); }
};

// The simple layout: the faces and the choices of one style, and functions that
// lay out text with them.
struct Setting {
  const ImageFace* own = nullptr;
  const ImageFace* fallback = nullptr;
  bool smallCapitals = false;
  bool oldstyleFigures = false;
  int spacing = 0;

  // Returns the glyph of a character that is in no ligature, by the rules for
  // small capitals and old-style figures at the top of this file. If neither
  // face has the character, returns the glyph of the style's face for a missing
  // character.
  Plain GlyphOf(std::uint32_t codePoint) const {
    Plain glyph;
    if (NeverDrawn(codePoint)) {
      return glyph;
    }
    if (smallCapitals && codePoint >= 'a' && codePoint <= 'z') {
      const std::uint32_t capital = codePoint - 'a' + 'A';
      if (own->glyphs.contains(bn::draw::kFirstSmallCapital + (codePoint - 'a'))) {
        glyph.code = bn::draw::kFirstSmallCapital + (codePoint - 'a');
        glyph.face = own;
        return glyph;
      }
      bool small = false;
      for (std::uint32_t letter = 0; letter < 26; ++letter) {
        small = small || own->glyphs.contains(bn::draw::kFirstSmallCapital + letter);
      }
      if (!small && own->glyphs.contains(capital)) {
        glyph.code = capital;
        glyph.face = own;
        return glyph;
      }
      if (!small && fallback != nullptr && fallback->glyphs.contains(capital)) {
        glyph.code = capital;
        glyph.face = fallback;
        return glyph;
      }
    }
    if (oldstyleFigures && codePoint >= '0' && codePoint <= '9' &&
        own->glyphs.contains(bn::draw::kFirstOldstyleFigure + (codePoint - '0'))) {
      glyph.code = bn::draw::kFirstOldstyleFigure + (codePoint - '0');
      glyph.face = own;
      return glyph;
    }
    glyph.code = codePoint;
    if (own->glyphs.contains(codePoint)) {
      glyph.face = own;
    } else if (fallback != nullptr && fallback->glyphs.contains(codePoint)) {
      glyph.face = fallback;
    } else {
      glyph.face = own;
      glyph.lacking = true;
    }
    return glyph;
  }

  Plain HyphenGlyph() const { return own->glyphs.contains(kHyphen) ? GlyphOf(kHyphen) : GlyphOf(kHyphenMinus); }

  // Returns the glyphs of `text` from byte `from` up to `to`, laid out as a
  // separate text. The glyph at each position is the face's first ligature
  // whose letters directly follow one another there, or else the glyph of the
  // character. Text with letter spacing has no ligatures.
  std::vector<Plain> Glyphs(std::string_view text, std::size_t from, std::size_t to) const {
    std::vector<Plain> singles;
    for (std::size_t at = from; at < to;) {
      const bn::core::Character character = bn::core::CharacterAt(text.substr(0, to), at);
      Plain glyph = GlyphOf(character.good ? character.codePoint : kReplacement);
      glyph.begin = at;
      glyph.end = at + character.bytes;
      singles.push_back(glyph);
      at = glyph.end;
    }
    std::vector<Plain> glyphs;
    for (std::size_t i = 0; i < singles.size();) {
      Plain glyph = singles[i];
      std::size_t taken = 1;
      if (glyph.Drawn() && spacing == 0) {
        for (const bn::test::ImageLigature& ligature : glyph.face->ligatures) {
          bool fits = i + ligature.letters.size() <= singles.size();
          for (std::size_t letter = 0; fits && letter < ligature.letters.size(); ++letter) {
            const Plain& one = singles[i + letter];
            fits = one.OfACharacter() && one.face == glyph.face && one.code == ligature.letters[letter];
          }
          if (fits) {
            taken = ligature.letters.size();
            glyph.end = singles[i + taken - 1].end;
            glyph.extra = ligature.extra;
            glyph.code = ligature.extra < 0 ? ligature.glyph : 0;
            break;
          }
        }
      }
      glyphs.push_back(glyph);
      i += taken;
    }
    return glyphs;
  }

  // Returns the number of pixels that the pen advances after `glyph`. `next` is
  // the glyph that follows, or null if none does.
  std::uint32_t Step(const Plain& glyph, const Plain* next) const {
    int quarters = static_cast<int>(glyph.Advance());
    if (next != nullptr && next->Drawn() && next->face == glyph.face && glyph.OfACharacter() && next->OfACharacter()) {
      const auto pair = glyph.face->kerning.find({glyph.code, next->code});
      quarters += pair == glyph.face->kerning.end() ? 0 : pair->second;
    }
    int pixels = (std::max(quarters, 0) + 2) / 4;
    const bool apart = next == nullptr || !next->Drawn() || (next->Advance() != 0 && !(glyph.Blank() && next->Blank()));
    pixels += apart ? spacing : 0;
    return static_cast<std::uint32_t>(std::max(pixels, 0));
  }

  // Returns the width of `glyphs`, in pixels, if `next` follows the last glyph.
  std::uint32_t Width(const std::vector<Plain>& glyphs, const Plain* next) const {
    std::uint32_t pixels = 0;
    for (std::size_t i = 0; i < glyphs.size(); ++i) {
      if (glyphs[i].Drawn()) {
        pixels += Step(glyphs[i], i + 1 < glyphs.size() ? &glyphs[i + 1] : next);
      }
    }
    return pixels;
  }
};

// The widths, hyphens, and line ends of the pieces, in pixels.
struct Measured {
  std::vector<std::uint32_t> widths;
  std::vector<std::uint32_t> hyphens;
  std::vector<std::uint32_t> lineEnds;
};

Measured MeasureOf(FaceMeasure& measure, std::string_view text, std::uint16_t style,
                   const std::vector<std::uint8_t>& ends) {
  // Each array has one element more than there are pieces, so that the target
  // can check that the measure does not write past the pieces.
  std::vector<std::uint16_t> widths(ends.size() + 1, 0xFFFF);
  std::vector<std::uint16_t> hyphens(ends.size() + 1, 0xFFFF);
  std::vector<std::uint16_t> lineEnds(ends.size() + 1, 0xFFFF);
  const std::uint64_t before = measure.BytesMeasured();
  measure.Measure(text, style, ends, std::span<std::uint16_t>(widths).first(ends.size()),
                  std::span<std::uint16_t>(hyphens).first(ends.size()),
                  std::span<std::uint16_t>(lineEnds).first(ends.size()));
  BN_FUZZ_CHECK(measure.BytesMeasured() == before + text.size(), "the bytes measured were not counted");
  BN_FUZZ_CHECK(widths.back() == 0xFFFF && hyphens.back() == 0xFFFF && lineEnds.back() == 0xFFFF,
                "a width was written past the pieces");
  std::vector<std::uint16_t> widthsAlone(ends.size(), 0xFFFF);
  std::vector<std::uint16_t> hyphensAlone(ends.size(), 0xFFFF);
  measure.Measure(text, style, ends, widthsAlone, hyphensAlone);
  BN_FUZZ_CHECK(std::equal(widthsAlone.begin(), widthsAlone.end(), widths.begin()) &&
                    std::equal(hyphensAlone.begin(), hyphensAlone.end(), hyphens.begin()),
                "asking for no line ends changed the widths");
  Measured measured;
  measured.widths.reserve(ends.size());
  measured.hyphens.reserve(ends.size());
  measured.lineEnds.reserve(ends.size());
  for (std::size_t i = 0; i < ends.size(); ++i) {
    BN_FUZZ_CHECK(widths[i] % 4 == 0 && hyphens[i] % 4 == 0 && lineEnds[i] % 4 == 0,
                  "a width is not a whole number of pixels");
    measured.widths.push_back(widths[i] / 4U);
    measured.hyphens.push_back(hyphens[i] / 4U);
    measured.lineEnds.push_back(lineEnds[i] / 4U);
  }
  return measured;
}

// Returns the measures of the same pieces in the simple layout.
Measured PlainMeasureOf(const Setting& setting, std::string_view text, const std::vector<std::uint8_t>& ends) {
  const std::vector<Plain> whole = setting.Glyphs(text, 0, text.size());
  const Plain hyphen = setting.HyphenGlyph();
  const std::uint32_t hyphenStep = setting.Step(hyphen, nullptr);
  Measured measured;
  measured.widths.reserve(ends.size());
  measured.hyphens.reserve(ends.size());
  measured.lineEnds.reserve(ends.size());
  std::uint32_t given = 0;
  for (const std::uint8_t end : ends) {
    const std::size_t cut = end;
    // Counts the glyphs of the whole text that end at or before the cut.
    // `inside` is whether the cut is inside the next glyph.
    std::size_t before = 0;
    while (before < whole.size() && whole[before].end <= cut) {
      ++before;
    }
    const bool inside = before < whole.size() && whole[before].begin < cut;
    const std::vector<Plain> first(whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>(before));
    std::uint32_t upTo = 0;
    std::uint32_t hyphened = 0;
    std::uint32_t alone = 0;
    if (!inside) {
      upTo = setting.Width(first, before < whole.size() ? &whole[before] : nullptr);
      hyphened = setting.Width(first, &hyphen) + hyphenStep;
      alone = setting.Width(first, nullptr);
    } else {
      // The letters of the ligature that are before the cut, laid out
      // separately, and then the hyphen.
      std::vector<Plain> head = first;
      const std::vector<Plain> letters = setting.Glyphs(text, whole[before].begin, cut);
      head.insert(head.end(), letters.begin(), letters.end());
      hyphened = setting.Width(head, &hyphen) + hyphenStep;
      alone = setting.Width(head, nullptr);
      // Compares the glyphs of the text after the cut with those of the whole
      // text after the ligature. The loop advances in the list that is behind.
      // It stops when the next glyphs of both lists begin at the same byte, or
      // after kMostGlyphsApart glyphs.
      const std::vector<Plain> fresh = setting.Glyphs(text, cut, text.size());
      std::size_t freshCount = 0;
      std::size_t wholeCount = before + 1;
      std::size_t freshAt = cut;
      std::size_t wholeAt = whole[before].end;
      bool fellIn = true;
      for (std::size_t glyphs = 0; freshAt != wholeAt; ++glyphs) {
        if (glyphs == FaceMeasure::kMostGlyphsApart) {
          fellIn = false;
          break;
        }
        if (freshAt < wholeAt) {
          freshAt = fresh[freshCount++].end;
        } else {
          wholeAt = whole[wholeCount++].end;
        }
      }
      if (fellIn) {
        const Plain* next = wholeCount < whole.size() ? &whole[wholeCount] : nullptr;
        const std::uint32_t all = setting.Width(
            std::vector<Plain>(whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>(wholeCount)), next);
        const std::uint32_t after = setting.Width(
            std::vector<Plain>(fresh.begin(), fresh.begin() + static_cast<std::ptrdiff_t>(freshCount)), next);
        upTo = all > after ? all - after : 0;
      } else {
        upTo = setting.Width(first, &whole[before]);
      }
    }
    upTo = std::max(upTo, given);
    measured.widths.push_back(upTo - given);
    measured.hyphens.push_back(hyphened > upTo ? hyphened - upTo : 0);
    measured.lineEnds.push_back(alone > upTo ? alone - upTo : 0);
    given = upTo;
  }
  return measured;
}

}  // namespace

// NOLINTNEXTLINE(readability-identifier-naming)
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  static const std::vector<ImageFace> kFaces = Faces();
  static const std::vector<std::uint8_t> kImage = bn::test::FontImageBytes(kFaces);
  bn::fuzz::Input input(data, size);
  const std::uint8_t choices = input.Byte();
  constexpr std::array<std::uint16_t, 4> kStyles = {0, 1, 2, bn::layout::kPictureStyle - 1};
  const std::uint16_t style = kStyles[choices & 3U];
  const bool withFallback = (choices & 4U) == 0;
  // The measure ignores these settings for a style number that is too large.
  const bool small = (choices & 8U) != 0 && style < FaceMeasure::kMostStyles;
  const bool oldstyle = (choices & 16U) != 0 && style < FaceMeasure::kMostStyles;
  const std::int16_t asked = kSpacings.at(choices >> 5U);
  const std::int16_t spacing = style < FaceMeasure::kMostStyles ? asked : std::int16_t{0};

  // The text, and the end of each piece.
  std::string text;
  std::vector<std::uint8_t> ends;
  for (const std::uint8_t byte : input.Rest()) {
    if (byte != 0) {
      if (text.size() < kMostText) {
        text.push_back(static_cast<char>(byte));
      }
    } else if (!text.empty() && ends.size() + 1 < kMostPieces && (ends.empty() || ends.back() != text.size())) {
      ends.push_back(static_cast<std::uint8_t>(text.size()));
    }
  }
  if (ends.empty() || ends.back() != text.size()) {
    ends.push_back(static_cast<std::uint8_t>(text.size()));
  }

  FontImage fonts;
  BN_FUZZ_CHECK(fonts.Open(kImage) == bn::draw::FontStatus::kOk, "the image made here would not open");
  FaceMeasure measure;
  measure.SetFace(0, fonts.FaceAt(0));
  measure.SetFace(1, fonts.FaceAt(1));
  if (withFallback) {
    measure.SetFallback(fonts.FaceAt(2));
  }
  measure.SetSmallCapitals(style, (choices & 8U) != 0);
  BN_FUZZ_CHECK(measure.SmallCapitalsOf(style) == small, "a style is in small capitals against what it was set");
  measure.SetOldstyleFigures(style, (choices & 16U) != 0);
  BN_FUZZ_CHECK(measure.OldstyleFiguresOf(style) == oldstyle, "a style has old-style figures against what was set");
  BN_FUZZ_CHECK(measure.SmallCapitalsOf(style) == small, "setting old-style figures changed small capitals");
  measure.SetLetterSpacing(style, asked);
  BN_FUZZ_CHECK(measure.LetterSpacingOf(style) == spacing, "a style has other letter spacing than what was set");
  const Setting setting{.own = style == 1 ? &kFaces[1] : &kFaces[0],
                        .fallback = withFallback ? &kFaces[2] : nullptr,
                        .smallCapitals = small,
                        .oldstyleFigures = oldstyle,
                        .spacing = spacing};

  // Compares the glyphs.
  const std::vector<Plain> wanted = setting.Glyphs(text, 0, text.size());
  GlyphRun run(measure, text, style);
  bn::draw::Glyph glyph;
  bool drawn = false;
  for (const Plain& plain : wanted) {
    BN_FUZZ_CHECK(run.At() == plain.begin, "a glyph does not begin where the one before it ended");
    BN_FUZZ_CHECK(run.Next(glyph, drawn), "the glyphs ended before the text did");
    BN_FUZZ_CHECK(run.At() == plain.end, "a glyph stands for other bytes than the plain setting's");
    BN_FUZZ_CHECK(drawn == plain.Drawn(), "a character is drawn that should not be, or the other way round");
    BN_FUZZ_CHECK(!drawn || glyph.advance == plain.Advance(), "a glyph is not the plain setting's");
  }
  BN_FUZZ_CHECK(run.At() == text.size() && !run.Next(glyph, drawn), "the glyphs went on past the text");

  // Compares the widths of the pieces.
  const Measured measured = MeasureOf(measure, text, style, ends);
  const Measured plain = PlainMeasureOf(setting, text, ends);
  BN_FUZZ_CHECK(measured.widths == plain.widths, "a piece is not as wide as the plain setting makes it");
  BN_FUZZ_CHECK(measured.hyphens == plain.hyphens, "a hyphen does not come to what the plain setting makes it");
  BN_FUZZ_CHECK(measured.lineEnds == plain.lineEnds, "a line end does not come to what the plain setting makes it");
  BN_FUZZ_CHECK(measured.lineEnds.back() == 0, "the end of the stretch adds to a line that ends there");

  // Measures the text as one piece, and then cut only between its glyphs.
  const std::vector<std::uint8_t> uncut = {static_cast<std::uint8_t>(text.size())};
  const std::uint32_t whole = setting.Width(wanted, nullptr);
  BN_FUZZ_CHECK(MeasureOf(measure, text, style, uncut).widths[0] == whole, "the whole is not its glyphs' steps");
  std::vector<std::uint8_t> between;
  for (const Plain& one : wanted) {
    if (between.size() + 1 < kMostPieces && one.end < text.size()) {
      between.push_back(static_cast<std::uint8_t>(one.end));
    }
  }
  between.push_back(static_cast<std::uint8_t>(text.size()));
  std::uint32_t sum = 0;
  for (const std::uint32_t width : MeasureOf(measure, text, style, between).widths) {
    sum += width;
  }
  BN_FUZZ_CHECK(sum == whole, "the pieces of a stretch cut between its glyphs do not add up to it");

  // Measures the same text in a style that represents a picture.
  const auto across = static_cast<std::uint32_t>(1U + choices);
  const Measured pictures =
      MeasureOf(measure, text, bn::layout::PictureStyle(static_cast<std::uint16_t>(4U * across)), ends);
  std::size_t from = 0;
  for (std::size_t piece = 0; piece < ends.size(); ++piece) {
    std::uint32_t count = 0;
    for (; from < ends[piece]; ++from) {
      count += bn::core::ContinuesCharacter(text[from]) ? 0U : 1U;
    }
    BN_FUZZ_CHECK(pictures.widths[piece] == std::min<std::uint32_t>(count * across, FaceMeasure::kMostPixels),
                  "a piece in a picture's style is not as wide as its pictures");
    BN_FUZZ_CHECK(pictures.hyphens[piece] == 0 && pictures.lineEnds[piece] == 0,
                  "a picture has a hyphen after it, or adds to a line that ends there");
  }
  return 0;
}
