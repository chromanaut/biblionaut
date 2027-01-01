// The fuzz target for layout::LinePlacer (layout/line_placer.h), which receives
// the text of a line in pieces, and places the line's glyphs.
//
// The input:
//
//   byte 0   bit 0:        the line shows a hyphen at its end
//            bit 1:        omit the fallback face
//            bits 2 to 7:  the width, in pixels, that the placer adds to the
//                          line to justify it
//
//   then the line's text. The bytes 0 to 7 in it are not text:
//
//     0        the target cuts the text there, and passes it to the placer in
//              pieces
//     1, 2, 3  the text that follows is in the serif, in its italic, or in a
//              style without its own face
//     4, 5, 6  the current style has letter spacing, for the whole line
//              (kSpacings)
//     7        the text that follows is in a style that represents an inline
//              picture. The picture's width, from 3 to 31 pixels, depends on
//              the length of the text before it
//
//   The target drops text past kMostText bytes. It gives the text marks of the
//   caller's own (GlyphSink::Step), which change every few bytes, and also cuts
//   the text where these marks change.
//
// The target always builds the same faces (Faces()): a serif that kerns and
// forms ligatures, an italic that kerns other pairs, and a fallback face with
// letters that the other two lack. It lowers the serif below the baseline, and
// raises the italic above it (kRises). It also sets a rise for the style
// without its own face, but that style must use the serif's rise. The serif and
// the italic have a combining dot below. The other combining marks are in the
// fallback face: an acute whose bitmap overlaps the rows of its letter, a
// macron above those rows, a tie over two letters, and a stroke through a
// letter. No combining mark has an advance.
//
// The target checks, for any input:
//
//   - The width of the line is the sum of these widths, from FaceMeasure:
//       - each stretch, which is text in one style without spaces, measured
//         separately. If a stretch is too long to draw at once, its parts are
//         measured separately too (layout/line_placer.h).
//       - each space, in its own style, or in style 0 if its style represents a
//         picture
//       - the extra width, if the line has a space
//       - the hyphen, if the line shows one and ends in a stretch
//   - The pen never moves back. Each glyph that has an advance is at the pen, at
//     the rise of its style, and not past the end of the line. A line without
//     spaces begins with its first glyph or picture.
//   - A combining mark is at the pen, or on its letter. The mark's letter is
//     the last glyph with an advance, if that glyph is in the same style and no
//     space or picture is between the two. If the placer moves the mark
//     sideways, the middle of the mark is within the letter's columns, except
//     for the slant of an italic. A moved mark does not overlap the rows of the
//     letter or of the marks already on the letter, unless it is the stroke.
//   - The placer reports every pen move, from the start of the line to its end.
//     Each move begins where the previous move ended. The placer reports a move
//     after its glyph or picture. The move begins at the pen position of the
//     picture, or of the glyph if it has an advance. The length of a picture's
//     move is the picture's width. The moves over spaces add up to the spaces
//     and the extra width. Each move has the rise of its style, or zero for a
//     picture.
//   - The glyphs, the pictures, and the moves do not depend on where the target
//     cuts the text. The glyphs and the moves do not depend on the caller's
//     marks. In a line with one such mark throughout, each move has that mark.
//   - A justified line has the same glyphs as the same line without
//     justification. Justification moves each glyph forward by at least as much
//     as the previous glyph, and by at most the extra width.
//   - The placer reports nothing for text that it receives before a line begins
//     or after it ends.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "draw/font.h"
#include "font_image.h"
#include "fuzz_support.h"
#include "layout/face_measure.h"
#include "layout/line_placer.h"
#include "layout/paragraph_setter.h"

namespace {

using bn::draw::FontImage;
using bn::layout::FaceMeasure;
using bn::layout::LinePlacer;
using bn::test::Block;
using bn::test::ImageFace;

constexpr std::size_t kMostText = 700;
constexpr std::int32_t kStart = 11;

// Returns a glyph whose bitmap begins `left` columns after the pen, and whose
// top is `top` rows above the baseline.
bn::test::ImageGlyph Picture(std::uint16_t advance, std::uint8_t width, std::uint8_t height, std::int8_t left,
                             std::int8_t top) {
  bn::test::ImageGlyph glyph = Block(advance, width, height);
  glyph.left = left;
  glyph.top = top;
  return glyph;
}

// Returns the serif, its italic, and the fallback face.
std::vector<ImageFace> Faces() {
  ImageFace serif = bn::test::EmptyFace(0, 0);
  ImageFace italic = bn::test::EmptyFace(0, bn::draw::kItalic);
  for (std::uint32_t letter = 'a'; letter <= 'z'; ++letter) {
    serif.glyphs[letter] = Block(static_cast<std::uint16_t>(40 + letter - 'a'), 8, 10);
    italic.glyphs[letter] = Block(static_cast<std::uint16_t>(50 + letter - 'a'), 8, 10);
  }
  serif.glyphs[' '] = bn::test::Blank(21);
  italic.glyphs[' '] = bn::test::Blank(26);
  serif.glyphs['-'] = Block(24, 5, 2);
  serif.glyphs[0x2010] = Block(26, 5, 2);
  italic.glyphs['-'] = Block(28, 5, 2);
  serif.glyphs[0xFFFD] = Block(60, 10, 12);
  serif.missing = Block(36, 8, 12);
  italic.missing = Block(38, 8, 12);
  // The ligatures ffi, fi, and ff.
  serif.extras = {Block(110, 24, 10), Block(78, 16, 10), Block(75, 16, 10)};
  serif.ligatures = {{.letters = {'f', 'f', 'i'}, .extra = 0},
                     {.letters = {'f', 'i'}, .extra = 1},
                     {.letters = {'f', 'f'}, .extra = 2}};
  serif.kerning[{'q', 'u'}] = -6;
  serif.kerning[{'k', 'z'}] = -1;
  serif.kerning[{'z', 'k'}] = 6;
  serif.kerning[{'k', 'k'}] = -60;
  serif.kerning[{'f', 0x2010}] = -6;
  serif.kerning[{'o', 0x2010}] = 5;
  italic.kerning[{'k', 'z'}] = -9;
  italic.kerning[{'f', '-'}] = -7;
  ImageFace fallback = bn::test::EmptyFace(3, 0);
  fallback.glyphs[0x3B1] = Block(45, 8, 10);
  fallback.glyphs[0x3B3] = Block(48, 8, 10);
  fallback.kerning[{0x3B1, 0x3B3}] = -8;
  serif.glyphs[0xA0] = bn::test::Blank(21);
  italic.glyphs[0xA0] = bn::test::Blank(26);
  for (ImageFace* face : {&serif, &italic}) {
    face->glyphs['p'] = Picture(static_cast<std::uint16_t>(face == &serif ? 55 : 65), 8, 14, 0, 10);
    face->glyphs[0x323] = Picture(0, 2, 2, -5, -1);
  }
  fallback.glyphs[0x301] = Block(0, 3, 3);
  fallback.glyphs[0x304] = Picture(0, 6, 2, -3, 14);
  fallback.glyphs[0x361] = Picture(0, 14, 3, -7, 15);
  fallback.glyphs[0x338] = Picture(0, 6, 18, -3, 15);
  return {serif, italic, fallback};
}

bool IsSpace(char ch) { return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n'; }
bool GoesOn(char ch) { return (static_cast<unsigned char>(ch) & 0xC0U) == 0x80U; }

// A glyph that the placer reported.
struct Told {
  std::uint32_t index = 0;
  std::uint16_t face = 0;
  std::int32_t pen = 0;
  std::int32_t rise = 0;
  std::int32_t advance = 0;  // Quarters of a pixel.
  // The edges of its bitmap: columns as pen positions, and rows above the line's
  // baseline.
  std::int32_t left = 0;
  std::int32_t right = 0;
  std::int32_t bottom = 0;
  std::int32_t top = 0;

  bool operator==(const Told&) const = default;
};

// The rises that the target sets for the serif, the italic, and the style
// without its own face. The placer must use the serif's rise for that last
// style.
constexpr std::array<std::int16_t, 3> kRises = {-4, 9, 23};

// The letter spacing, in pixels, for a byte of 4, 5, or 6.
constexpr std::array<std::int16_t, 3> kSpacings = {3, -2, -30};

using Step = bn::layout::GlyphSink::Step;

class Teller final : public bn::layout::GlyphSink {
 public:
  void OnGlyph(const bn::draw::Glyph& glyph, std::int32_t pen, std::int32_t rise) noexcept override {
    told.push_back({.index = glyph.index,
                    .face = glyph.face,
                    .pen = pen,
                    .rise = rise,
                    .advance = glyph.advance,
                    .left = pen + glyph.left,
                    .right = pen + glyph.left + glyph.width,
                    .bottom = rise + glyph.top - glyph.height,
                    .top = rise + glyph.top});
  }
  void OnStep(const Step& step) noexcept override { steps.push_back(step); }
  void OnPicture(std::int32_t pen, std::uint16_t width) noexcept override { pictures.emplace_back(pen, width); }
  std::vector<Told> told;
  std::vector<Step> steps;
  std::vector<std::pair<std::int32_t, std::uint16_t>> pictures;
};

// Returns whether the moves of two lines are the same. Compares their marks too
// if `marks` is true.
bool SameSteps(const std::vector<Step>& one, const std::vector<Step>& other, bool marks) {
  return std::ranges::equal(one, other, [marks](const Step& a, const Step& b) {
    return a.from == b.from && a.to == b.to && a.rise == b.rise && a.style == b.style && a.space == b.space &&
           (!marks || a.marks == b.marks);
  });
}

// The width of a stretch, and of a hyphen after it, in pixels.
struct Measured {
  std::uint32_t width = 0;
  std::uint32_t hyphen = 0;
};

Measured MeasureOf(FaceMeasure& measure, std::string_view stretch, std::uint16_t style) {
  const std::array<std::uint8_t, 1> ends{static_cast<std::uint8_t>(stretch.size())};
  std::array<std::uint16_t, 1> widths{};
  std::array<std::uint16_t, 1> hyphens{};
  measure.Measure(stretch, style, ends, widths, hyphens);
  BN_FUZZ_CHECK(widths[0] % FaceMeasure::kUnitsToAPixel == 0 && hyphens[0] % FaceMeasure::kUnitsToAPixel == 0,
                "the measure gave a width that is not whole pixels");
  return {.width = std::uint32_t{widths[0]} / FaceMeasure::kUnitsToAPixel,
          .hyphen = std::uint32_t{hyphens[0]} / FaceMeasure::kUnitsToAPixel};
}

// Checks the position of each combining mark, which is a glyph without an
// advance. `moves` has one move for each glyph, and others for the spaces and
// the pictures.
void CheckMarks(const std::vector<Told>& glyphs, const std::vector<Step>& moves) {
  const Told* letter = nullptr;
  std::uint16_t style = 0;  // The style of the letter.
  // The rows of the letter and of the marks on it.
  std::int32_t bottom = 0;
  std::int32_t top = 0;
  std::size_t next = 0;
  for (const Step& move : moves) {
    if (move.space || bn::layout::IsPictureStyle(move.style)) {
      letter = nullptr;
      continue;
    }
    const Told& glyph = glyphs[next];
    ++next;
    if (glyph.advance != 0) {
      letter = &glyph;
      style = move.style;
      bottom = glyph.bottom;
      top = glyph.top;
      continue;
    }
    if (glyph.pen == move.from && glyph.rise == move.rise) {
      continue;
    }
    BN_FUZZ_CHECK(letter != nullptr && style == move.style, "a mark is off the pen with no letter before it");
    // Compares twice the middle of each, because that is an integer. The width
    // of a letter without a bitmap is its advance.
    const std::int32_t width =
        letter->right > letter->left ? letter->right - letter->left : letter->advance / FaceMeasure::kUnitsToAPixel;
    const std::int32_t across = std::abs(glyph.left + glyph.right - ((2 * letter->left) + width));
    const std::int32_t up = std::abs(glyph.bottom + glyph.top - letter->bottom - letter->top);
    BN_FUZZ_CHECK(glyph.pen == move.from || across <= width + (up / 5) + 2, "a mark is beside its letter");
    // In these faces, a mark above a letter has its whole bitmap above the
    // baseline, and a mark below a letter has its whole bitmap below. Only the
    // stroke crosses the baseline, and it may overlap its letter.
    if (glyph.bottom - glyph.rise >= 0) {
      BN_FUZZ_CHECK(glyph.bottom >= top, "a mark above is in the rows of its letter or of another mark");
    } else if (glyph.top - glyph.rise <= 0) {
      BN_FUZZ_CHECK(glyph.top <= bottom, "a mark below is in the rows of its letter or of another mark");
    }
    bottom = std::min(bottom, glyph.bottom);
    top = std::max(top, glyph.top);
  }
}

}  // namespace

// NOLINTNEXTLINE(readability-identifier-naming)
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  static const std::vector<std::uint8_t> kImage = bn::test::FontImageBytes(Faces());
  bn::fuzz::Input input(data, size);
  const std::uint32_t choices = input.Byte();
  const bool hyphen = (choices & 1U) != 0;
  const bool withFallback = (choices & 2U) == 0;
  const std::uint32_t spread = choices >> 2U;

  // The text, the style of each byte, and the positions of the cuts.
  std::string text;
  std::vector<std::uint16_t> styles;
  std::vector<std::size_t> cuts;
  std::uint16_t style = 0;
  std::array<std::int16_t, 3> spacings{};
  for (const std::uint8_t byte : input.Rest()) {
    if (byte == 0) {
      cuts.push_back(text.size());
    } else if (byte <= 3) {
      style = static_cast<std::uint16_t>(byte - 1);
    } else if (byte <= 6) {
      if (style < spacings.size()) {
        spacings.at(style) = kSpacings.at(std::size_t{byte} - 4);
      }
    } else if (byte == 7) {
      style = bn::layout::PictureStyle(static_cast<std::uint16_t>(4 * (3 + (text.size() % 29))));
    } else if (text.size() < kMostText) {
      text.push_back(static_cast<char>(byte));
      styles.push_back(style);
    }
  }

  FontImage fonts;
  BN_FUZZ_CHECK(fonts.Open(kImage) == bn::draw::FontStatus::kOk, "the image made here would not open");
  FaceMeasure measure;
  measure.SetFace(0, fonts.FaceAt(0));
  measure.SetFace(1, fonts.FaceAt(1));
  if (withFallback) {
    measure.SetFallback(fonts.FaceAt(2));
  }
  for (std::size_t i = 0; i < kRises.size(); ++i) {
    measure.SetRise(static_cast<std::uint16_t>(i), kRises[i]);
    measure.SetLetterSpacing(static_cast<std::uint16_t>(i), spacings.at(i));
  }

  // The caller's marks for each byte, which change every few bytes.
  std::vector<std::uint8_t> marks(text.size());
  for (std::size_t at = 0; at < text.size(); ++at) {
    marks[at] = static_cast<std::uint8_t>(((at / 5) + (at / 7)) % 4);
  }

  // Adds up the width of the line from its stretches and spaces. A stretch has
  // the style of its first byte. A byte that continues a character has the style
  // of the previous byte.
  std::uint32_t expected = 0;
  std::uint32_t spacedBy = 0;  // The distance that the spaces move the pen.
  std::uint16_t places = 0;
  bool endsInStretch = false;
  Measured last;
  std::string stretch;
  std::uint16_t stretchStyle = 0;
  bool inSpace = false;
  const auto flush = [&] {
    if (!stretch.empty()) {
      last = MeasureOf(measure, stretch, stretchStyle);
      expected += last.width;
      stretch.clear();
    }
  };
  for (std::size_t at = 0; at < text.size(); ++at) {
    const char ch = text[at];
    if (IsSpace(ch)) {
      flush();
      endsInStretch = false;
      places = static_cast<std::uint16_t>(places + (inSpace ? 0 : 1));
      inSpace = true;
      if (ch != '\n') {
        expected += measure.SpaceWidth(styles[at]) / FaceMeasure::kUnitsToAPixel;
        spacedBy += measure.SpaceWidth(styles[at]) / FaceMeasure::kUnitsToAPixel;
      }
      continue;
    }
    inSpace = false;
    const bool goesOn = GoesOn(ch) && !stretch.empty();
    if (!goesOn && !stretch.empty() && styles[at] != stretchStyle) {
      flush();
    }
    // The placer divides a stretch that is too long to draw at once. It ends a
    // part only after a whole character, or after three more bytes that
    // continue a character.
    if (stretch.size() >= LinePlacer::kMostStretchBytes &&
        (!goesOn || stretch.size() == LinePlacer::kMostStretchBytes + 3)) {
      flush();
    }
    if (stretch.empty() && !goesOn) {
      stretchStyle = styles[at];
    }
    stretch.push_back(ch);
    endsInStretch = true;
  }
  flush();
  // The target requests a hyphen only if the line ends in a stretch, as the
  // setter does.
  const bool shown = hyphen && endsInStretch;
  expected += shown ? last.hyphen : 0;
  expected += places > 0 ? spread : 0;
  spacedBy += places > 0 ? spread : 0;

  // Passes the line to the placer in pieces. Cuts the text at the positions in
  // `at`, and where the style or the marks change. `marksOf` has the marks of
  // each byte. Returns the end of the line.
  const auto place = [&](const std::vector<std::size_t>& at, Teller& teller, const std::vector<std::uint8_t>& marksOf) {
    LinePlacer placer(measure);
    placer.Add("not yet", 0);
    BN_FUZZ_CHECK(placer.End(true) == 0 && teller.told.empty(), "something was placed before a line was begun");
    placer.Begin(teller, kStart, spread, places);
    std::size_t from = 0;
    std::size_t nextCut = 0;
    while (from < text.size()) {
      while (nextCut < at.size() && at[nextCut] <= from) {
        ++nextCut;
      }
      std::size_t until = nextCut < at.size() ? std::min(at[nextCut], text.size()) : text.size();
      for (std::size_t i = from + 1; i < until; ++i) {
        if (styles[i] != styles[from] || marksOf[i] != marksOf[from]) {
          until = i;
          break;
        }
      }
      placer.Add(std::string_view(text).substr(from, until - from), styles[from], marksOf[from]);
      from = until;
    }
    const std::int32_t end = placer.End(shown);
    const std::size_t told = teller.told.size();
    placer.Add("no more", 0);
    BN_FUZZ_CHECK(placer.End(true) == end && teller.told.size() == told, "something was placed after a line was over");
    return end;
  };
  Teller inPieces;
  const std::int32_t end = place(cuts, inPieces, marks);
  BN_FUZZ_CHECK(end - kStart == static_cast<std::int32_t>(expected),
                "a line does not end where the measure says its text comes to");
  std::int32_t before = kStart;
  for (const Told& told : inPieces.told) {
    if (told.advance == 0) {
      continue;
    }
    BN_FUZZ_CHECK(told.pen >= before && told.pen <= end, "the pen went back, or past the line's end");
    before = told.pen;
  }
  // Whether the line begins with a picture.
  const bool pictureFirst =
      !inPieces.pictures.empty() && (inPieces.told.empty() || inPieces.pictures[0].first <= inPieces.told[0].pen);
  BN_FUZZ_CHECK(inPieces.told.empty() || places > 0 || inPieces.told[0].pen == kStart ||
                    (pictureFirst && inPieces.pictures[0].first == kStart),
                "the first glyph or picture of a line with no space in it is not at its start");
  for (const Told& told : inPieces.told) {
    if (told.advance == 0) {
      continue;
    }
    // Faces 0, 1, and 2 are the serif, the italic, and the fallback face. A glyph
    // of the fallback face has the rise of the style's face.
    const bool own = told.face < 2 && told.rise == kRises[told.face];
    const bool lent = told.face == 2 && (told.rise == kRises[0] || told.rise == kRises[1]);
    BN_FUZZ_CHECK(own || lent, "a glyph is told of as standing where its style does not");
  }

  // Checks every pen move, in order.
  std::int32_t movedTo = kStart;
  std::size_t glyph = 0;
  std::size_t picture = 0;
  std::uint32_t spaced = 0;
  for (const Step& step : inPieces.steps) {
    BN_FUZZ_CHECK(step.from == movedTo, "a move of the pen does not begin where the one before ended");
    movedTo = step.to;
    // The style without its own face has the serif's rise. A picture is on the
    // baseline.
    const bool drawn = bn::layout::IsPictureStyle(step.style);
    BN_FUZZ_CHECK((drawn ? step.rise == 0 && !step.space
                         : step.style < kRises.size() && step.rise == kRises[step.style < 2 ? step.style : 0]) &&
                      step.marks <= LinePlacer::kMarks,
                  "a move is told with a style, a rise or marks it cannot have");
    if (step.space) {
      spaced += static_cast<std::uint32_t>(step.to - step.from);
      continue;
    }
    if (drawn) {
      BN_FUZZ_CHECK(picture < inPieces.pictures.size() && inPieces.pictures[picture].first == step.from &&
                        step.to - step.from == inPieces.pictures[picture].second &&
                        step.to - step.from == bn::layout::PictureWidth(step.style) / FaceMeasure::kUnitsToAPixel,
                    "a picture's move is not told after it, from where it was told the pen is and as wide as it");
      ++picture;
      continue;
    }
    BN_FUZZ_CHECK(
        glyph < inPieces.told.size() && (inPieces.told[glyph].advance == 0 || inPieces.told[glyph].pen == step.from),
        "a glyph's move is not told after it, from where it was told the pen is");
    ++glyph;
  }
  BN_FUZZ_CHECK(movedTo == end && glyph == inPieces.told.size() && picture == inPieces.pictures.size(),
                "the moves told do not come to the line's end, or a glyph's or a picture's is missing");
  BN_FUZZ_CHECK(spaced == spacedBy, "the moves over spaces are not as far as the spaces and the spread");
  CheckMarks(inPieces.told, inPieces.steps);

  // Places the line again, cut only where its style or its marks change.
  Teller whole;
  BN_FUZZ_CHECK(place({}, whole, marks) == end, "a line ends otherwise when its text is cut otherwise");
  BN_FUZZ_CHECK(whole.told == inPieces.told && whole.pictures == inPieces.pictures,
                "a line's glyphs or pictures are others when its text is cut otherwise");
  BN_FUZZ_CHECK(SameSteps(whole.steps, inPieces.steps, true),
                "a line's moves are others when its text is cut otherwise");

  // Places the line again with one of the caller's marks throughout.
  const auto mark = static_cast<std::uint8_t>(1 + (text.size() % 3));
  Teller marked;
  BN_FUZZ_CHECK(place(cuts, marked, std::vector<std::uint8_t>(text.size(), mark)) == end,
                "a line ends otherwise with other marks");
  BN_FUZZ_CHECK(marked.told == inPieces.told && SameSteps(marked.steps, inPieces.steps, false),
                "a line's glyphs or moves are others with other marks");
  BN_FUZZ_CHECK(std::ranges::all_of(marked.steps, [mark](const Step& step) { return step.marks == mark; }),
                "a move of a line given one mark throughout is told with another");

  // Places the line again without justification, one byte at a time.
  if (places > 0 && spread > 0) {
    const std::uint32_t was = spread;
    Teller plain;
    LinePlacer placer(measure);
    placer.Begin(plain, kStart, 0, places);
    for (std::size_t at = 0; at < text.size(); ++at) {
      placer.Add(std::string_view(text).substr(at, 1), styles[at], marks[at]);
    }
    const std::int32_t plainEnd = placer.End(shown);
    BN_FUZZ_CHECK(end - plainEnd == static_cast<std::int32_t>(was), "what a line is spread by is not all in it");
    BN_FUZZ_CHECK(plain.told.size() == whole.told.size(), "a line spread has other glyphs than it has as it stands");
    std::int32_t shift = 0;
    for (std::size_t i = 0; i < plain.told.size(); ++i) {
      const std::int32_t now = whole.told[i].pen - plain.told[i].pen;
      BN_FUZZ_CHECK(now >= shift && now <= static_cast<std::int32_t>(was), "a glyph of a line spread is out of place");
      shift = now;
    }
  }
  return 0;
}
