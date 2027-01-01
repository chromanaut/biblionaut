// The fuzz target for the line placer (layout/line_placer.h), which places
// the glyphs of a line of laid-out text and receives a book's text one line
// at a time, in pieces.
//
// The input:
//
//   byte 0   bit 0:        the line shows a hyphen at its end
//            bit 1:        there is no fallback face
//            bits 2 to 7:  the extra width, in pixels, that justifies the
//                          line
//
//   then the line's text. Seven bytes in it are not text: 1, 2 and 3 put
//   what follows in the serif, in its italic and in a style that has no face
//   of its own; 4, 5 and 6 give the style they stand in letter spacing, of 3,
//   -2 and -30 pixels, for the whole line; and 7 puts what follows in a style
//   that stands for an inline picture, 3 to 31 pixels wide by how
//   much text comes before it. A byte of 0 is not text either: the target
//   passes the text to the placer in pieces, cut at each 0. The target drops
//   text past
//   kMostText bytes. It passes the text with marks that change every few
//   bytes, which it computes from each byte's position, and also cuts the
//   text where the marks change.
//
// The target builds the same faces for every input: a serif that kerns and
// forms ligatures, an italic that kerns other pairs, and a fallback face
// with letters that neither has. The serif stands below the baseline and
// the italic above it. The target also assigns the style with no face of its
// own a third vertical position, which that style does not use. The serif
// and the italic have a blank no-break space, a p that extends below the
// baseline, and a combining dot below. The other combining marks are in the
// fallback face: an acute whose bitmap is in the rows of its letter, a macron
// above those rows, a tie over two letters, and a stroke through a letter. No
// mark has an advance.
//
// What must hold for any input:
//
//   - the line ends where the widths that the measure finds for its parts
//     add up to:
//       - each stretch between spaces in one style is as wide as the
//         measure finds it when it measures the stretch by itself, and the
//         placer draws a stretch that is too long to draw as one in the
//         parts that the header specifies;
//       - each space is as wide as its style's space, and as style 0's in a
//         picture's style;
//       - the line includes all of the extra width, if it has a place
//         between words;
//       - where a line that ends in a stretch shows a hyphen, the line
//         includes the width that the measure finds for a hyphen there;
//   - the pen never moves back. The placer reports each glyph that has an
//     advance at the pen, and never past the line's end. In a line with no
//     space, the first glyph, or a picture before it, is at the line's start;
//   - the placer reports a combining mark, a glyph with no advance, at the pen,
//     or moves it onto its letter: the last glyph with an advance, if it is in
//     the same style and no space or picture is between them. If the placer
//     moves the mark sideways, the middle of the mark is within the letter's
//     columns, allowing for the slant of an italic. A moved mark clears the
//     rows of the letter and of the marks already on it, unless it goes through
//     the letter;
//   - a justified line has the same glyphs as the same line without
//     justification, each at the same position or further on, moved by no
//     less than the glyph before it and by no more than the extra width;
//   - the placer reports each glyph with an advance at its style's vertical
//     position: a glyph from the serif or the italic at that face's own
//     position, and a glyph from the fallback face at the serif's or the
//     italic's;
//   - the placer reports the same glyphs at the same positions however the
//     text is cut into pieces;
//   - the placer reports every pen move, from the line's start to its end, each
//     starting where the previous move ended. A glyph's move comes after the
//     glyph, and starts at the pen position reported for it if the glyph has
//     an advance. A picture's move comes after the picture, starts at the pen
//     position reported for it, and is as long as the picture is wide. The
//     moves over spaces add up to the spaces and the extra width. Each move
//     has its style's rise, none for a picture, and the moves are the same
//     however the text is cut;
//   - the marks change nothing about the glyphs or the pen moves, and a
//     line with one mark throughout carries that mark on every move;
//   - the placer reports nothing before a line begins or after it ends.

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

// Returns a glyph whose bitmap begins `left` columns after the pen, with its
// top `top` rows above the baseline.
bn::test::ImageGlyph Picture(std::uint16_t advance, std::uint8_t width, std::uint8_t height, std::int8_t left,
                             std::int8_t top) {
  bn::test::ImageGlyph glyph = Block(advance, width, height);
  glyph.left = left;
  glyph.top = top;
  return glyph;
}

// The faces: the serif, its italic and the fallback.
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
  // Two f's and an i, an f and an i, two f's.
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

// What the placer reports for each glyph of a line.
struct Told {
  std::uint32_t index = 0;
  std::uint16_t face = 0;
  std::int32_t pen = 0;
  std::int32_t rise = 0;
  std::int32_t advance = 0;  // Quarters of a pixel.
  // The edges of its bitmap: columns in pen positions, and rows above the
  // line's baseline.
  std::int32_t left = 0;
  std::int32_t right = 0;
  std::int32_t bottom = 0;
  std::int32_t top = 0;

  bool operator==(const Told&) const = default;
};

// How far above the baseline each style's text stands: the serif, the
// italic, and the style with no face of its own, which uses the serif's.
constexpr std::array<std::int16_t, 3> kRises = {-4, 9, 23};

// The letter spacing that a byte of 4, 5 or 6 gives a style.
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

// Whether two lines' moves are the same, with or without their marks.
bool SameSteps(const std::vector<Step>& one, const std::vector<Step>& other, bool marks) {
  return std::ranges::equal(one, other, [marks](const Step& a, const Step& b) {
    return a.from == b.from && a.to == b.to && a.rise == b.rise && a.style == b.style && a.space == b.space &&
           (!marks || a.marks == b.marks);
  });
}

// How wide a stretch is, and how wide a hyphen after it is, in pixels, as
// the measure finds them.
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

// Checks the position of each combining mark, a glyph with no advance, against
// its letter. `moves` has one move for each glyph, and others for the spaces
// and the pictures.
void CheckMarks(const std::vector<Told>& glyphs, const std::vector<Step>& moves) {
  const Told* letter = nullptr;
  std::uint16_t style = 0;  // The letter's.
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
    // Twice each middle is a whole number. The width of a letter with no bitmap
    // is its advance.
    const std::int32_t width =
        letter->right > letter->left ? letter->right - letter->left : letter->advance / FaceMeasure::kUnitsToAPixel;
    const std::int32_t across = std::abs(glyph.left + glyph.right - ((2 * letter->left) + width));
    const std::int32_t up = std::abs(glyph.bottom + glyph.top - letter->bottom - letter->top);
    BN_FUZZ_CHECK(glyph.pen == move.from || across <= width + (up / 5) + 2, "a mark is beside its letter");
    // In these faces, the bitmap of a mark above is wholly above the baseline,
    // and the bitmap of a mark below is wholly below it. Only the stroke, which
    // may overlap its letter, crosses the baseline.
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

  // The text, the style of each of its bytes, and where the input cuts it.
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

  // The marks of each byte, which change every few bytes.
  std::vector<std::uint8_t> marks(text.size());
  for (std::size_t at = 0; at < text.size(); ++at) {
    marks[at] = static_cast<std::uint8_t>(((at / 5) + (at / 7)) % 4);
  }

  // The line's width as the measure finds it: its stretches, each in the
  // style of its first byte, where a byte that continues a character takes
  // the style of the byte before it; and its spaces.
  std::uint32_t expected = 0;
  std::uint32_t spacedBy = 0;  // How far its spaces move the pen.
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
    // A stretch too long to draw as one goes in parts, with a character in
    // progress finished first, and in that character's style.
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
  // The target requests a hyphen only where the line ends in a stretch, as
  // the setter does.
  const bool shown = hyphen && endsInStretch;
  expected += shown ? last.hyphen : 0;
  expected += places > 0 ? spread : 0;
  spacedBy += places > 0 ? spread : 0;

  // Passes the line to the placer in pieces, with `marksOf` as the marks of
  // its bytes: cut at the positions in `at`, and wherever the style or the
  // marks change.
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
  // What the line begins with: its first glyph, or a picture before it.
  const bool pictureFirst =
      !inPieces.pictures.empty() && (inPieces.told.empty() || inPieces.pictures[0].first <= inPieces.told[0].pen);
  BN_FUZZ_CHECK(inPieces.told.empty() || places > 0 || inPieces.told[0].pen == kStart ||
                    (pictureFirst && inPieces.pictures[0].first == kStart),
                "the first glyph or picture of a line with no space in it is not at its start");
  for (const Told& told : inPieces.told) {
    if (told.advance == 0) {
      continue;
    }
    // The faces are the image's first three, in order.
    const bool own = told.face < 2 && told.rise == kRises[told.face];
    const bool lent = told.face == 2 && (told.rise == kRises[0] || told.rise == kRises[1]);
    BN_FUZZ_CHECK(own || lent, "a glyph is told of as standing where its style does not");
  }

  // Every pen move, in order, with a glyph's move after the glyph and a
  // picture's after the picture.
  std::int32_t movedTo = kStart;
  std::size_t glyph = 0;
  std::size_t picture = 0;
  std::uint32_t spaced = 0;
  for (const Step& step : inPieces.steps) {
    BN_FUZZ_CHECK(step.from == movedTo, "a move of the pen does not begin where the one before ended");
    movedTo = step.to;
    // The style with no face of its own stands where the serif does, and a
    // picture on the baseline.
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

  // The line passed whole, except where its style or its marks change: the
  // same glyphs at the same positions, and the same moves.
  Teller whole;
  BN_FUZZ_CHECK(place({}, whole, marks) == end, "a line ends otherwise when its text is cut otherwise");
  BN_FUZZ_CHECK(whole.told == inPieces.told && whole.pictures == inPieces.pictures,
                "a line's glyphs or pictures are others when its text is cut otherwise");
  BN_FUZZ_CHECK(SameSteps(whole.steps, inPieces.steps, true),
                "a line's moves are others when its text is cut otherwise");

  // With one mark throughout: the same glyphs and moves, and every move
  // carries that mark.
  const auto mark = static_cast<std::uint8_t>(1 + (text.size() % 3));
  Teller marked;
  BN_FUZZ_CHECK(place(cuts, marked, std::vector<std::uint8_t>(text.size(), mark)) == end,
                "a line ends otherwise with other marks");
  BN_FUZZ_CHECK(marked.told == inPieces.told && SameSteps(marked.steps, inPieces.steps, false),
                "a line's glyphs or moves are others with other marks");
  BN_FUZZ_CHECK(std::ranges::all_of(marked.steps, [mark](const Step& step) { return step.marks == mark; }),
                "a move of a line given one mark throughout is told with another");

  // Without justification, each glyph lies further left by the extra width
  // that the places between words before it receive. Each place receives
  // the same share of the extra width, or one pixel more.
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
