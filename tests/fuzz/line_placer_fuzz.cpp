// The fuzz target for what says where the glyphs of a line of set text go
// (layout/line_placer.h), which is given the text of a book a line at a
// time, in pieces.
//
// What it is given:
//
//   byte 0   bit 0:        a hyphen is shown at the line's end
//            bit 1:        there is no fallback face
//            bits 2 to 7:  how many pixels the line is spread by
//
//   then the line's text. Three bytes in it are not text: 1, 2 and 3 put
//   what follows in the serif, in its italic and in a style that has no
//   face of its own; and a byte of 0 is not text either: the text is given
//   to the placer in pieces, cut there. Text past kMostText bytes is left
//   out. The text is given with marks that change every few bytes, worked
//   out here from where a byte is, and is cut where they change as well.
//
// The faces are the same every time, made here: a serif that kerns and
// joins letters, an italic that kerns other pairs, and a fallback face with
// letters neither has. The serif stands below the baseline and the italic
// above it, and the style with no face of its own is given somewhere else
// again, which it does not have.
//
// What has to hold, whatever the bytes are:
//
//   - the line ends where the measure says its text comes to: each stretch
//     between spaces in one style as wide as the measure finds it set by
//     itself, a stretch longer than is drawn as one taken in the parts the
//     header says; each space as wide as its style's; all of what the line
//     is spread by, if it has a place between words; and, where a hyphen is
//     shown after a line that ends in a stretch, what the measure says a
//     hyphen there comes to;
//   - the pen never goes back, and each glyph is told of where the pen then
//     is: the first at the line's start, in a line with no space in it, and
//     none past its end;
//   - a line that is spread has the glyphs it has as it stands, each as
//     far on or further than it stands there, by no less than the glyph
//     before it and by no more than the line is spread by;
//   - each glyph is told of as standing where its style does: one of the
//     serif's or the italic's own faces where that does, and one of the
//     fallback's where one of the two does;
//   - the same glyphs at the same places are told of however the text is
//     cut into pieces;
//   - every move of the pen is told: from the line's start each from where
//     the one before ended, to the line's end; a glyph's after the glyph,
//     from where it was told the pen is, as many as there are glyphs; and
//     the moves over spaces as far as the spaces and what is spread come
//     to; each with the rise of its style, and the same moves however the
//     text is cut;
//   - the marks change nothing told of the glyphs or of where the pen goes,
//     and a line given one mark throughout has it with every move;
//   - nothing is told of before a line is begun or after it is over.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "draw/font.h"
#include "font_image.h"
#include "fuzz_support.h"
#include "layout/face_measure.h"
#include "layout/line_placer.h"

namespace {

using bn::draw::FontImage;
using bn::layout::FaceMeasure;
using bn::layout::LinePlacer;
using bn::test::Block;
using bn::test::ImageFace;

constexpr std::size_t kMostText = 700;
constexpr std::int32_t kStart = 11;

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
  return {serif, italic, fallback};
}

bool IsSpace(char ch) { return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n'; }
bool GoesOn(char ch) { return (static_cast<unsigned char>(ch) & 0xC0U) == 0x80U; }

// What is told of a line.
struct Told {
  std::uint32_t index = 0;
  std::uint16_t face = 0;
  std::int32_t pen = 0;
  std::int32_t rise = 0;

  bool operator==(const Told&) const = default;
};

// Where each style's text stands: the serif, the italic, and the style with
// no face of its own, which has the serif's.
constexpr std::array<std::int16_t, 3> kRises = {-4, 9, 23};

using Step = bn::layout::GlyphSink::Step;

class Teller final : public bn::layout::GlyphSink {
 public:
  void OnGlyph(const bn::draw::Glyph& glyph, std::int32_t pen, std::int32_t rise) noexcept override {
    told.push_back({.index = glyph.index, .face = glyph.face, .pen = pen, .rise = rise});
  }
  void OnStep(const Step& step) noexcept override { steps.push_back(step); }
  std::vector<Told> told;
  std::vector<Step> steps;
};

// Whether two lines' moves are the same, their marks or not.
bool SameSteps(const std::vector<Step>& one, const std::vector<Step>& other, bool marks) {
  return std::equal(one.begin(), one.end(), other.begin(), other.end(), [marks](const Step& a, const Step& b) {
    return a.from == b.from && a.to == b.to && a.rise == b.rise && a.style == b.style && a.space == b.space &&
           (!marks || a.marks == b.marks);
  });
}

// How wide a stretch is, and what a hyphen after it comes to, in pixels, as
// the measure has them.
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

}  // namespace

// NOLINTNEXTLINE(readability-identifier-naming)
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  static const std::vector<std::uint8_t> kImage = bn::test::FontImageBytes(Faces());
  bn::fuzz::Input input(data, size);
  const std::uint32_t choices = input.Byte();
  const bool hyphen = (choices & 1U) != 0;
  const bool withFallback = (choices & 2U) == 0;
  const std::uint32_t spread = choices >> 2U;

  // The text, the style of each of its bytes, and where it is cut.
  std::string text;
  std::vector<std::uint16_t> styles;
  std::vector<std::size_t> cuts;
  std::uint16_t style = 0;
  for (const std::uint8_t byte : input.Rest()) {
    if (byte == 0) {
      cuts.push_back(text.size());
    } else if (byte <= 3) {
      style = static_cast<std::uint16_t>(byte - 1);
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
  }

  // The marks of each byte, which change every few bytes.
  std::vector<std::uint8_t> marks(text.size());
  for (std::size_t at = 0; at < text.size(); ++at) {
    marks[at] = static_cast<std::uint8_t>(((at / 5) + (at / 7)) % 4);
  }

  // What the line comes to, by the measure: its stretches, each in the
  // style its first byte is in, a byte that goes on with a character in
  // the style of the byte before it; and its spaces.
  std::uint32_t expected = 0;
  std::uint32_t spacedBy = 0;  // What its spaces move the pen.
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
    // A stretch too long to be drawn as one: in parts, a character under
    // way finished first.
    if (stretch.size() >= LinePlacer::kMostStretchBytes &&
        (!goesOn || stretch.size() == LinePlacer::kMostStretchBytes + 3)) {
      flush();
    }
    if (stretch.empty()) {
      stretchStyle = styles[at];
    }
    stretch.push_back(ch);
    endsInStretch = true;
  }
  flush();
  // A hyphen is asked for only where the line ends in a stretch, as the
  // setter asks for one.
  const bool shown = hyphen && endsInStretch;
  expected += shown ? last.hyphen : 0;
  expected += places > 0 ? spread : 0;
  spacedBy += places > 0 ? spread : 0;

  // The line given to the placer in its pieces, with `marksOf` its bytes:
  // cut where the input says, and wherever the style or the marks change.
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
    BN_FUZZ_CHECK(told.pen >= before && told.pen <= end, "the pen went back, or past the line's end");
    before = told.pen;
  }
  BN_FUZZ_CHECK(inPieces.told.empty() || places > 0 || inPieces.told[0].pen == kStart,
                "the first glyph of a line with no space in it is not at its start");
  for (const Told& told : inPieces.told) {
    // The faces are the image's first three, in order.
    const bool own = told.face < 2 && told.rise == kRises[told.face];
    const bool lent = told.face == 2 && (told.rise == kRises[0] || told.rise == kRises[1]);
    BN_FUZZ_CHECK(own || lent, "a glyph is told of as standing where its style does not");
  }

  // Every move of the pen, in order, a glyph's after the glyph.
  std::int32_t movedTo = kStart;
  std::size_t glyph = 0;
  std::uint32_t spaced = 0;
  for (const Step& step : inPieces.steps) {
    BN_FUZZ_CHECK(step.from == movedTo, "a move of the pen does not begin where the one before ended");
    movedTo = step.to;
    // The style with no face of its own stands where the serif does.
    BN_FUZZ_CHECK(step.style < kRises.size() && step.rise == kRises[step.style < 2 ? step.style : 0] &&
                      step.marks <= LinePlacer::kMarks,
                  "a move is told with a style, a rise or marks it cannot have");
    if (step.space) {
      spaced += static_cast<std::uint32_t>(step.to - step.from);
      continue;
    }
    BN_FUZZ_CHECK(glyph < inPieces.told.size() && inPieces.told[glyph].pen == step.from,
                  "a glyph's move is not told after it, from where it was told the pen is");
    ++glyph;
  }
  BN_FUZZ_CHECK(movedTo == end && glyph == inPieces.told.size(),
                "the moves told do not come to the line's end, or a glyph's is missing");
  BN_FUZZ_CHECK(spaced == spacedBy, "the moves over spaces are not as far as the spaces and the spread");

  // Whole, but for its changes of style and of marks: the same glyphs at
  // the same places, and the same moves.
  Teller whole;
  BN_FUZZ_CHECK(place({}, whole, marks) == end, "a line ends otherwise when its text is cut otherwise");
  BN_FUZZ_CHECK(whole.told == inPieces.told, "a line's glyphs are others when its text is cut otherwise");
  BN_FUZZ_CHECK(SameSteps(whole.steps, inPieces.steps, true),
                "a line's moves are others when its text is cut otherwise");

  // With one mark throughout: the same, every move with it.
  const auto mark = static_cast<std::uint8_t>(1 + (text.size() % 3));
  Teller marked;
  BN_FUZZ_CHECK(place(cuts, marked, std::vector<std::uint8_t>(text.size(), mark)) == end,
                "a line ends otherwise with other marks");
  BN_FUZZ_CHECK(marked.told == inPieces.told && SameSteps(marked.steps, inPieces.steps, false),
                "a line's glyphs or moves are others with other marks");
  BN_FUZZ_CHECK(
      std::all_of(marked.steps.begin(), marked.steps.end(), [mark](const Step& step) { return step.marks == mark; }),
      "a move of a line given one mark throughout is told with another");

  // Not spread at all, each glyph is as much further left as the places
  // before it have of what is spread: more at each place, by the same or a
  // pixel more.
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
