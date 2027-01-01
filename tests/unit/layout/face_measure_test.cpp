#include "layout/face_measure.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "draw/font.h"
#include "font_image.h"
#include "hyphenation/built_in.h"
#include "layout/hyphenator.h"
#include "layout/line_breaker.h"
#include "layout/paragraph_setter.h"

namespace {

using bn::draw::FaceRole;
using bn::draw::FontImage;
using bn::draw::FontStatus;
using bn::draw::Glyph;
using bn::layout::FaceMeasure;
using bn::layout::GlyphRun;
using bn::test::Block;
using bn::test::FontImageBytes;
using bn::test::ImageFace;

// Three faces. In the serif, the letters a to z have advances from 40 quarters
// of a pixel upward, each a quarter more than the one before. In the italic,
// each letter's advance is 10 quarters more. The fallback has a Greek alpha,
// which neither of the others has. So in the serif an a is 10 pixels wide,
// a b 10.25, a c 10.5, a d 10.75 and an e 11.
//
// The serif kerns five pairs, which the image stores in quarters of a pixel. It
// moves a u after a q half a pixel closer, a z after a k a quarter of a pixel
// closer, a k after a z a pixel and a half further away, a k after a k 15
// pixels closer, which is more than a k's width, and a k after a hyphen-minus
// two pixels closer. The italic kerns a z after a k by more. The fallback also
// has a Greek gamma, and kerns it after an alpha.
//
// The serif has four ligatures, and tries them in this order. Two f's and an i
// are a glyph of 27.5 pixels that no character maps to. An f and an i are the
// glyph of U+FB01, of 20 pixels. Two f's are another glyph that no character
// maps to, of 19.5 pixels. An f and an l are the glyph of U+FB02, of 21 pixels.
// The serif has no ligature for two f's and an l. It kerns a c after its fi a
// pixel closer, and the hyphen after its f a pixel and a half closer. The
// italic joins an f and an i and nothing else, and the fallback joins a Greek
// delta and an epsilon.
std::vector<std::uint8_t> ThreeFaces() {
  ImageFace serif = bn::test::EmptyFace(0, 0);
  ImageFace italic = bn::test::EmptyFace(0, bn::draw::kItalic);
  for (std::uint32_t letter = 'a'; letter <= 'z'; ++letter) {
    serif.glyphs[letter] = Block(static_cast<std::uint16_t>(40 + letter - 'a'), 8, 10);
    italic.glyphs[letter] = Block(static_cast<std::uint16_t>(50 + letter - 'a'), 8, 10);
  }
  serif.glyphs[' '] = bn::test::Blank(20);
  italic.glyphs[' '] = bn::test::Blank(22);
  serif.glyphs['-'] = Block(24, 5, 2);
  serif.glyphs[0x2010] = Block(26, 5, 2);
  italic.glyphs['-'] = Block(28, 5, 2);
  serif.glyphs[0xE9] = Block(47, 8, 13);
  serif.glyphs[0xFFFD] = Block(60, 10, 12, 2);
  serif.missing = Block(36, 8, 12, 1);
  italic.missing = Block(38, 8, 12, 1);
  serif.kerning[{'q', 'u'}] = -2;
  serif.kerning[{'k', 'z'}] = -1;
  serif.kerning[{'z', 'k'}] = 6;
  serif.kerning[{'k', 'k'}] = -60;
  serif.kerning[{'-', 'k'}] = -8;
  serif.glyphs[0xFB01] = Block(80, 16, 10);
  serif.glyphs[0xFB02] = Block(84, 16, 10);
  serif.extras = {Block(110, 24, 10), Block(78, 16, 10)};
  serif.ligatures = {{.letters = {'f', 'f', 'i'}, .extra = 0},
                     {.letters = {'f', 'i'}, .glyph = 0xFB01},
                     {.letters = {'f', 'f'}, .extra = 1},
                     {.letters = {'f', 'l'}, .glyph = 0xFB02}};
  serif.kerning[{0xFB01, 'c'}] = -4;
  serif.kerning[{'f', 0x2010}] = -6;
  italic.extras = {Block(90, 16, 10)};
  italic.ligatures = {{.letters = {'f', 'i'}, .extra = 0}};
  italic.kerning[{'k', 'z'}] = -9;
  italic.kerning[{'k', '-'}] = -8;
  ImageFace fallback = bn::test::EmptyFace(3, 0);
  fallback.glyphs[0x3B1] = Block(45, 8, 10);
  fallback.glyphs[0x3B3] = Block(48, 8, 10);
  fallback.kerning[{0x3B1, 0x3B3}] = -8;
  fallback.glyphs[0x3B4] = Block(44, 8, 10);
  fallback.glyphs[0x3B5] = Block(44, 8, 10);
  fallback.extras = {Block(70, 14, 10)};
  fallback.ligatures = {{.letters = {0x3B4, 0x3B5}, .extra = 0}};
  fallback.glyphs['a'] = Block(99, 8, 10);  // Never used: the serif has one.
  return FontImageBytes({serif, italic, fallback});
}

class FaceMeasureTest : public testing::Test {
 protected:
  void SetUp() override {
    ASSERT_EQ(fonts_.Open(image_), FontStatus::kOk);
    measure_.SetFace(0, fonts_.Find(FaceRole::kSerif, 0, 20));
    measure_.SetFace(1, fonts_.Find(FaceRole::kSerif, bn::draw::kItalic, 20));
    measure_.SetFallback(fonts_.Find(FaceRole::kFallback, 0, 20));
  }

  // What Measure() returns for a stretch of text, converted to pixels: the
  // widths of its pieces, and the hyphen width of each.
  struct Measured {
    std::vector<std::uint32_t> widths;
    std::vector<std::uint32_t> hyphens;
    std::vector<std::uint32_t> lineEnds;
  };

  // Cuts `text` before each byte offset in `cuts`, and measures the pieces.
  Measured Pieces(std::string_view text, const std::vector<std::size_t>& cuts, std::uint16_t style = 0) {
    std::vector<std::uint8_t> ends;
    ends.reserve(cuts.size() + 1);
    for (const std::size_t cut : cuts) {
      ends.push_back(static_cast<std::uint8_t>(cut));
    }
    ends.push_back(static_cast<std::uint8_t>(text.size()));
    std::vector<std::uint16_t> widths(ends.size(), 0xFFFF);
    std::vector<std::uint16_t> hyphens(ends.size(), 0xFFFF);
    std::vector<std::uint16_t> lineEnds(ends.size(), 0xFFFF);
    measure_.Measure(text, style, ends, widths, hyphens, lineEnds);
    // Without line ends, the widths and the hyphens are the same.
    std::vector<std::uint16_t> widthsAlone(ends.size(), 0xFFFF);
    std::vector<std::uint16_t> hyphensAlone(ends.size(), 0xFFFF);
    measure_.Measure(text, style, ends, widthsAlone, hyphensAlone);
    EXPECT_EQ(widthsAlone, widths) << text;
    EXPECT_EQ(hyphensAlone, hyphens) << text;
    Measured measured;
    measured.widths.reserve(ends.size());
    measured.hyphens.reserve(ends.size());
    measured.lineEnds.reserve(ends.size());
    for (std::size_t i = 0; i < ends.size(); ++i) {
      EXPECT_EQ(widths[i] % 4, 0) << text << " " << i;
      EXPECT_EQ(hyphens[i] % 4, 0) << text << " " << i;
      EXPECT_EQ(lineEnds[i] % 4, 0) << text << " " << i;
      measured.widths.push_back(widths[i] / 4U);
      measured.hyphens.push_back(hyphens[i] / 4U);
      measured.lineEnds.push_back(lineEnds[i] / 4U);
    }
    // A line that ends with the stretch gains nothing at its end.
    EXPECT_EQ(measured.lineEnds.back(), 0U) << text;
    return measured;
  }

  // The glyphs that `text` is drawn with: each glyph's advance, and the byte
  // offset where the next glyph begins. A character that is not drawn has an
  // advance of 0.
  std::vector<std::pair<std::uint16_t, std::size_t>> Glyphs(std::string_view text, std::uint16_t style = 0) {
    std::vector<std::pair<std::uint16_t, std::size_t>> glyphs;
    GlyphRun run(measure_, text, style);
    Glyph glyph;
    bool drawn = false;
    EXPECT_EQ(run.At(), 0U);
    while (run.Next(glyph, drawn)) {
      glyphs.emplace_back(drawn ? glyph.advance : 0, run.At());
    }
    EXPECT_EQ(run.At(), text.size());
    EXPECT_FALSE(run.Next(glyph, drawn));
    return glyphs;
  }

  // The width of `text` as one piece.
  std::uint16_t Width(std::string_view text, std::uint16_t style = 0) {
    const std::array<std::uint8_t, 1> ends = {static_cast<std::uint8_t>(text.size())};
    std::array<std::uint16_t, 1> widths{};
    measure_.Measure(text, style, ends, widths, hyphens_);
    return widths[0];
  }

  std::vector<std::uint8_t> image_ = ThreeFaces();
  FontImage fonts_;
  FaceMeasure measure_;
  // Receives the hyphen widths of a call in tests that do not check them.
  std::array<std::uint16_t, 8> hyphens_{};
};

TEST_F(FaceMeasureTest, MovesThePenAWholeNumberOfPixelsAfterAGlyphRoundingAHalfUp) {
  const auto step = [](std::uint16_t advance) {
    Glyph glyph;
    glyph.advance = advance;
    return FaceMeasure::PenStep(glyph);
  };
  EXPECT_EQ(step(0), 0);
  EXPECT_EQ(step(1), 0);
  EXPECT_EQ(step(2), 1);
  EXPECT_EQ(step(40), 10);
  EXPECT_EQ(step(41), 10);
  EXPECT_EQ(step(42), 11);
  EXPECT_EQ(step(43), 11);
  EXPECT_EQ(step(44), 11);
  EXPECT_EQ(step(0xFFFF), 0x4000);
}

TEST_F(FaceMeasureTest, MeasuresAPieceAsTheSumOfItsGlyphsStepsInWholePixels) {
  // The pieces "hyph", "en" and "ation". In pixels, h is 12 wide, y 16, p 14,
  // e 11, n 13, a 10, t 15, i 12 and o 14, and a width counts four units to
  // the pixel.
  const std::array<std::uint8_t, 3> ends = {4, 6, 11};
  std::array<std::uint16_t, 3> widths{};
  measure_.Measure("hyphenation", 0, ends, widths, hyphens_);
  EXPECT_EQ(widths,
            (std::array<std::uint16_t, 3>{4 * (12 + 16 + 14 + 12), 4 * (11 + 13), 4 * (10 + 15 + 12 + 14 + 13)}));
  EXPECT_EQ(measure_.BytesMeasured(), 11U);

  // In style 1, the italic's widths apply: 12.5, 12.75 and 13 pixels.
  EXPECT_EQ(Width("abc", 1), 4 * (13 + 13 + 13));
  EXPECT_EQ(measure_.BytesMeasured(), 14U);
  EXPECT_EQ(Width(""), 0);
}

TEST_F(FaceMeasureTest, MeasuresALetterAtTheSameWidthWhereverItAppears) {
  // A c is 10.5 pixels wide. Eight of them add up to 84 pixels unrounded, and a
  // pen rounded to the nearest pixel after each c would move 11 and 10
  // alternately. Here each c is 11, wherever the word is cut.
  EXPECT_EQ(Width("cccccccc"), 4 * 8 * 11);
  const std::array<std::uint8_t, 8> ends = {1, 2, 3, 4, 5, 6, 7, 8};
  std::array<std::uint16_t, 8> widths{};
  measure_.Measure("cccccccc", 0, ends, widths, hyphens_);
  for (const std::uint16_t width : widths) {
    EXPECT_EQ(width, 4 * 11);
  }
  // A b, of 10.25 pixels, is 10 every time.
  const std::array<std::uint8_t, 3> uneven = {1, 5, 8};
  std::array<std::uint16_t, 3> pieces{};
  measure_.Measure("bbbbbbbb", 0, uneven, pieces, hyphens_);
  EXPECT_EQ(pieces, (std::array<std::uint16_t, 3>{4 * 10, 4 * 40, 4 * 30}));
}

TEST_F(FaceMeasureTest, KernsALetterWithTheNextBeforeItRoundsTheStep) {
  const auto glyph = [&](std::uint16_t style, std::uint32_t codePoint) {
    Glyph found;
    EXPECT_TRUE(measure_.GlyphFor(style, codePoint, found)) << codePoint;
    return found;
  };
  // A k is 12.5 pixels wide: 13 by itself, and 12 before a z, which the serif
  // kerns a quarter of a pixel closer. A kerning of less than half a pixel
  // moves a letter a whole pixel or not at all, depending on the fraction of a
  // pixel in its advance.
  EXPECT_EQ(FaceMeasure::PenStep(glyph(0, 'k')), 13);
  EXPECT_EQ(measure_.PenStep(0, glyph(0, 'k'), glyph(0, 'z')), 12);
  // A q is 14 pixels wide, and 13.5 before a u: the step is 14 either way.
  EXPECT_EQ(FaceMeasure::PenStep(glyph(0, 'q')), 14);
  EXPECT_EQ(measure_.PenStep(0, glyph(0, 'q'), glyph(0, 'u')), 14);
  // A z is 16.25 pixels wide, and 17.75 before a k.
  EXPECT_EQ(FaceMeasure::PenStep(glyph(0, 'z')), 16);
  EXPECT_EQ(measure_.PenStep(0, glyph(0, 'z'), glyph(0, 'k')), 18);
  // The same letters in the other order are a different pair, and most pairs
  // are not kerned.
  EXPECT_EQ(measure_.PenStep(0, glyph(0, 'u'), glyph(0, 'q')), FaceMeasure::PenStep(glyph(0, 'u')));
  EXPECT_EQ(measure_.PenStep(0, glyph(0, 'k'), glyph(0, 'a')), 13);
  // The pen never moves backward.
  EXPECT_EQ(measure_.PenStep(0, glyph(0, 'k'), glyph(0, 'k')), 0);

  // Another style's face kerns as that face does: the italic's k is 15 pixels
  // wide, and 12.75 before a z.
  EXPECT_EQ(FaceMeasure::PenStep(glyph(1, 'k')), 15);
  EXPECT_EQ(measure_.PenStep(1, glyph(1, 'k'), glyph(1, 'z')), 13);
  // Glyphs of two different faces are not kerned, whichever style the call
  // names.
  EXPECT_EQ(measure_.PenStep(0, glyph(0, 'k'), glyph(1, 'z')), 13);
  EXPECT_EQ(measure_.PenStep(1, glyph(1, 'k'), glyph(0, 'z')), 15);
  EXPECT_EQ(measure_.PenStep(1, glyph(0, 'k'), glyph(0, 'z')), 13);

  // The fallback face kerns the glyphs it supplies: an alpha is 11.25 pixels
  // wide, and 9.25 before a gamma. It does not kern them with a letter from the
  // style's own face.
  EXPECT_EQ(FaceMeasure::PenStep(glyph(0, 0x3B1)), 11);
  EXPECT_EQ(measure_.PenStep(0, glyph(0, 0x3B1), glyph(0, 0x3B3)), 9);
  EXPECT_EQ(measure_.PenStep(1, glyph(1, 0x3B1), glyph(1, 0x3B3)), 9);
  EXPECT_EQ(measure_.PenStep(0, glyph(0, 'k'), glyph(0, 0x3B3)), 13);
  EXPECT_EQ(measure_.PenStep(0, glyph(0, 0x3B1), glyph(0, 'k')), 11);
  // Without a fallback face, the pair is not kerned: both letters are the
  // style's glyph 0.
  measure_.SetFallback({});
  EXPECT_EQ(measure_.PenStep(0, glyph(0, 0x3B1), glyph(0, 0x3B3)), FaceMeasure::PenStep(glyph(0, 0x3B1)));
}

TEST_F(FaceMeasureTest, IncludesTheMovesOfAGlyphsSidesBeforeItRoundsTheStep) {
  // An n of 12.5 pixels whose right side was moved back 20 64ths to align its
  // stems, and an i whose left side was moved forward 25. The moves put the two
  // glyphs 45 64ths further apart than the font places them, and the step
  // subtracts that: 11.8 pixels, rounded to 12, where it would be 13 without
  // the moves.
  Glyph n;
  n.advance = 50;
  n.rightMoved = -20;
  Glyph i;
  i.advance = 24;
  i.leftMoved = 25;
  EXPECT_EQ(measure_.PenStep(0, n, i), 12);
  // With both moves reversed, the glyphs are closer by as much: 13.2 pixels,
  // rounded to 13.
  n.rightMoved = 20;
  i.leftMoved = -25;
  EXPECT_EQ(measure_.PenStep(0, n, i), 13);
  // By itself, at the end of a stretch, the n's step includes its right side's
  // move: 12.8 pixels.
  EXPECT_EQ(FaceMeasure::PenStep(n), 13);
  n.rightMoved = -20;
  EXPECT_EQ(FaceMeasure::PenStep(n), 12);
  // A glyph's own left side's move and the next glyph's right side's move do
  // not count.
  n.leftMoved = 100;
  i.rightMoved = -100;
  EXPECT_EQ(FaceMeasure::PenStep(n), 12);
  EXPECT_EQ(measure_.PenStep(0, n, i), 13);
  // Nor do the moves ever move the pen backward.
  Glyph mark;
  mark.rightMoved = -100;
  EXPECT_EQ(FaceMeasure::PenStep(mark), 0);
  EXPECT_EQ(measure_.PenStep(0, mark, i), 0);
}

TEST(FaceMeasure, MeasuresAWordAsItIsDrawnWithItsGlyphsSidesMoved) {
  // An n of 12.5 pixels whose left side was moved forward 10 64ths and its
  // right side back 30, and an i of 6 pixels whose left side was moved back 20
  // and its right side forward 25.
  ImageFace face = bn::test::EmptyFace(0, 0);
  face.glyphs['n'] = Block(50, 12, 9);
  face.glyphs['n'].leftMoved = 10;
  face.glyphs['n'].rightMoved = -30;
  face.glyphs['i'] = Block(24, 3, 12);
  face.glyphs['i'].leftMoved = -20;
  face.glyphs['i'].rightMoved = 25;
  const std::vector<std::uint8_t> image = FontImageBytes({face});
  FontImage fonts;
  ASSERT_EQ(fonts.Open(image), FontStatus::kOk);
  FaceMeasure measure;
  measure.SetFace(0, fonts.Find(FaceRole::kSerif, 0, 20));
  const std::array<std::uint8_t, 1> ends = {4};
  std::array<std::uint16_t, 1> widths{};
  std::array<std::uint16_t, 1> hyphens{};
  // From n to i: 12.5 pixels, with the two 10 64ths further apart, is 12.34,
  // rounded to 12. From i to n: 6, with the two 15 64ths closer, is 6.23,
  // rounded to 6. From n to n: 12.5, with the two 40 64ths further apart, is
  // 11.88, rounded to 12. The last n by itself: 12.5, with its right side 30
  // 64ths back, is 12.03, rounded to 12. Without the moves, the steps would be
  // 13, 6, 13 and 13.
  measure.Measure("ninn", 0, ends, widths, hyphens);
  EXPECT_EQ(widths[0], 4 * (12 + 6 + 12 + 12));
}

TEST_F(FaceMeasureTest, MeasuresAWordWithItsLettersKerned) {
  // The last letter has nothing after it, so its step is its own.
  EXPECT_EQ(Width("kz"), 4 * (12 + 16));
  EXPECT_EQ(Width("zk"), 4 * (18 + 13));
  EXPECT_EQ(Width("kzk"), 4 * (12 + 18 + 13));
  // In the italic, a z is 18.75 pixels wide.
  EXPECT_EQ(Width("kz", 1), 4 * (13 + 19));
  // The same two letters are the same distance apart wherever they appear in a
  // word.
  EXPECT_EQ(Width("akzkzkza"), 4 * (10 + 12 + 18 + 12 + 18 + 12 + 16 + 10));
  // Letters from the fallback between letters of the style's own face: k,
  // alpha, gamma, z.
  EXPECT_EQ(Width("k\xCE\xB1\xCE\xB3z"), 4 * (13 + 9 + 12 + 16));
}

TEST_F(FaceMeasureTest, KernsAcrossWhereAWordIsCutIntoPieces) {
  // A word cut after every letter. Each piece is as wide as its letter's step
  // before the next letter, so the pieces add up to the word wherever it is
  // cut, and a pair is as far apart with a cut between them as without one.
  const std::array<std::uint8_t, 6> ends = {1, 2, 3, 4, 5, 6};
  std::array<std::uint16_t, 6> widths{};
  measure_.Measure("kzkzkz", 0, ends, widths, hyphens_);
  EXPECT_EQ(widths, (std::array<std::uint16_t, 6>{4 * 12, 4 * 18, 4 * 12, 4 * 18, 4 * 12, 4 * 16}));
  EXPECT_EQ(Width("kzkzkz"), 4 * (12 + 18 + 12 + 18 + 12 + 16));
  // Cut in two, with an empty piece at the end.
  const std::array<std::uint8_t, 3> uneven = {3, 6, 6};
  std::array<std::uint16_t, 3> pieces{};
  measure_.Measure("kzkzkz", 0, uneven, pieces, hyphens_);
  EXPECT_EQ(pieces, (std::array<std::uint16_t, 3>{4 * (12 + 18 + 12), 4 * (18 + 12 + 16), 0}));
  // With an empty piece in the middle, the measure kerns the letter before it
  // with the letter after it.
  const std::array<std::uint8_t, 3> hollow = {1, 1, 2};
  measure_.Measure("kz", 0, hollow, pieces, hyphens_);
  EXPECT_EQ(pieces, (std::array<std::uint16_t, 3>{4 * 12, 0, 4 * 16}));
}

TEST_F(FaceMeasureTest, KernsNothingAcrossWhatIsNotDrawn) {
  // A soft hyphen between a k and a z, or a zero width space: the k is as wide
  // as it is by itself.
  EXPECT_EQ(Width("k\xC2\xADz"), 4 * (13 + 16));
  EXPECT_EQ(Width("k\xE2\x80\x8Bz"), 4 * (13 + 16));
  // The measure kerns the letters after it with one another again.
  EXPECT_EQ(Width("k\xC2\xADzk"), 4 * (13 + 18 + 13));
}

TEST_F(FaceMeasureTest, MeasuresACharacterOfSeveralBytesInThePieceItBegins) {
  // "c", "é" and "s": the é is two bytes.
  const std::array<std::uint8_t, 2> ends = {3, 4};
  std::array<std::uint16_t, 2> widths{};
  measure_.Measure("c\xC3\xA9s", 0, ends, widths, hyphens_);
  // 10.5, 11.75 and 14.5 pixels.
  EXPECT_EQ(widths, (std::array<std::uint16_t, 2>{4 * (11 + 12), 4 * 15}));
}

TEST_F(FaceMeasureTest, ReturnsTheSpaceAndTheHyphenOfAStyle) {
  // Each is rounded to the nearest pixel, as a letter is: spaces of 5 and 5.5
  // pixels.
  EXPECT_EQ(measure_.SpaceWidth(0), 4 * 5);
  EXPECT_EQ(measure_.SpaceWidth(1), 4 * 6);
  // The serif has U+2010, of 6.5 pixels, and the measure uses it. The italic
  // has only a hyphen-minus, of 7 pixels. After a letter that is not kerned
  // with it, a hyphen's width is its own.
  EXPECT_EQ(Pieces("abc", {}).hyphens, (std::vector<std::uint32_t>{7}));
  EXPECT_EQ(Pieces("abc", {1, 2}).hyphens, (std::vector<std::uint32_t>{7, 7, 7}));
  EXPECT_EQ(Pieces("abc", {}, 1).hyphens, (std::vector<std::uint32_t>{7}));
  // And after no letter at all.
  EXPECT_EQ(Pieces("", {}).hyphens, (std::vector<std::uint32_t>{7}));
  Glyph glyph;
  ASSERT_TRUE(measure_.HyphenGlyph(0, glyph));
  EXPECT_EQ(glyph.advance, 26);
  ASSERT_TRUE(measure_.HyphenGlyph(1, glyph));
  EXPECT_EQ(glyph.advance, 28);
}

TEST_F(FaceMeasureTest, DrawsWhatAStyleLacksFromTheFallbackAndThenAsGlyphZero) {
  Glyph glyph;
  // The serif's own a, not the fallback's.
  ASSERT_TRUE(measure_.GlyphFor(0, 'a', glyph));
  EXPECT_EQ(glyph.advance, 40);
  // Only the fallback has an alpha.
  ASSERT_TRUE(measure_.GlyphFor(0, 0x3B1, glyph));
  EXPECT_EQ(glyph.advance, 45);
  ASSERT_TRUE(measure_.GlyphFor(1, 0x3B1, glyph));
  EXPECT_EQ(glyph.advance, 45);
  // No face has a beta: each style uses its own face's glyph for a missing
  // character.
  ASSERT_TRUE(measure_.GlyphFor(0, 0x3B2, glyph));
  EXPECT_EQ(glyph.advance, 36);
  EXPECT_EQ(glyph.index, 0U);
  ASSERT_TRUE(measure_.GlyphFor(1, 0x3B2, glyph));
  EXPECT_EQ(glyph.advance, 38);
  // The measure measures them as they are drawn: an a, an alpha and a beta, of
  // 10, 11.25 and 9 pixels.
  EXPECT_EQ(Width("a\xCE\xB1\xCE\xB2"), 4 * (10 + 11 + 9));

  // Without a fallback, a character that the style lacks is its glyph 0.
  measure_.SetFallback({});
  ASSERT_TRUE(measure_.GlyphFor(0, 0x3B1, glyph));
  EXPECT_EQ(glyph.advance, 36);
}

TEST_F(FaceMeasureTest, MeasuresASoftHyphenAndAZeroWidthSpaceAsZeroWidth) {
  EXPECT_FALSE(FaceMeasure::Drawn(0x00AD));
  EXPECT_FALSE(FaceMeasure::Drawn(0x200B));
  EXPECT_TRUE(FaceMeasure::Drawn('a'));
  Glyph glyph;
  EXPECT_FALSE(measure_.GlyphFor(0, 0x00AD, glyph));
  EXPECT_FALSE(measure_.GlyphFor(0, 0x200B, glyph));
  // "a", a soft hyphen, "b", a zero width space, "c".
  EXPECT_EQ(Width("a\xC2\xAD"
                  "b\xE2\x80\x8B"
                  "c"),
            4 * (10 + 10 + 11));
}

TEST(FaceMeasure, DrawsEveryCharacterButThoseUnicodeRecommendsShowingAsNothing) {
  // The first and the last character of each run of them, listed here a second
  // time, independently of the code's own list.
  const std::vector<std::pair<std::uint32_t, std::uint32_t>> runs = {
      {0x00AD, 0x00AD}, {0x034F, 0x034F}, {0x061C, 0x061C},   {0x115F, 0x1160},   {0x17B4, 0x17B5},   {0x180B, 0x180F},
      {0x200B, 0x200F}, {0x202A, 0x202E}, {0x2060, 0x206F},   {0x3164, 0x3164},   {0xFE00, 0xFE0F},   {0xFEFF, 0xFEFF},
      {0xFFA0, 0xFFA0}, {0xFFF0, 0xFFF8}, {0x1BCA0, 0x1BCA3}, {0x1D173, 0x1D17A}, {0xE0000, 0xE0FFF},
  };
  for (const auto& [first, last] : runs) {
    EXPECT_FALSE(FaceMeasure::Drawn(first)) << std::hex << first;
    EXPECT_FALSE(FaceMeasure::Drawn(last)) << std::hex << last;
    EXPECT_FALSE(FaceMeasure::Drawn((first + last) / 2)) << std::hex << first;
    EXPECT_TRUE(FaceMeasure::Drawn(first - 1)) << std::hex << first;
    EXPECT_TRUE(FaceMeasure::Drawn(last + 1)) << std::hex << last;
  }
  // There are exactly 4,174 of them among all possible characters.
  std::size_t notDrawn = 0;
  for (std::uint32_t codePoint = 0; codePoint <= 0x10FFFF; ++codePoint) {
    if (!FaceMeasure::Drawn(codePoint)) {
      ++notDrawn;
    }
  }
  EXPECT_EQ(notDrawn, 4174U);
  // The characters that appear beside them in a book are drawn: a no-break
  // space, a dash, quotation marks, an ellipsis, an arrow and the replacement
  // character.
  for (const std::uint32_t codePoint : {0x00A0U, 0x2014U, 0x2019U, 0x201CU, 0x2026U, 0x202FU, 0x21A9U, 0xFFFDU}) {
    EXPECT_TRUE(FaceMeasure::Drawn(codePoint)) << std::hex << codePoint;
  }
}

TEST_F(FaceMeasureTest, MeasuresACharacterThatIsNotDrawnAsZeroWidth) {
  // A word joiner, U+FEFF, a variation selector, a zero width non-joiner, a
  // direction mark, and a tag, which is four bytes long.
  Glyph glyph;
  for (const std::uint32_t codePoint : {0x2060U, 0xFEFFU, 0xFE0EU, 0x200CU, 0x200EU, 0xE0001U}) {
    EXPECT_FALSE(measure_.GlyphFor(0, codePoint, glyph)) << std::hex << codePoint;
    EXPECT_FALSE(measure_.GlyphFor(1, codePoint, glyph)) << std::hex << codePoint;
  }
  // "a", a word joiner, "b", U+FEFF, "c", a variation selector and a tag.
  const std::string_view text =
      "a\xE2\x81\xA0"
      "b\xEF\xBB\xBF"
      "c\xEF\xB8\x8E\xF3\xA0\x80\x81";
  EXPECT_EQ(Width(text), 4 * (10 + 10 + 11));
  EXPECT_EQ(Glyphs(text), (std::vector<std::pair<std::uint16_t, std::size_t>>{
                              {40, 1}, {0, 4}, {41, 5}, {0, 8}, {42, 9}, {0, 12}, {0, 16}}));
  // One by itself has no width, and neither do several together.
  EXPECT_EQ(Width("\xE2\x81\xA0"), 0);
  EXPECT_EQ(Width("\xEF\xBB\xBF\xE2\x81\xA0\xEF\xB8\x8E"), 0);
  // A piece that ends before one or after one is as wide as its letters.
  EXPECT_EQ(Pieces("a\xE2\x81\xA0"
                   "b",
                   {1})
                .widths,
            (std::vector<std::uint32_t>{10, 10}));
  EXPECT_EQ(Pieces("a\xE2\x81\xA0"
                   "b",
                   {4})
                .widths,
            (std::vector<std::uint32_t>{10, 10}));
}

TEST_F(FaceMeasureTest, KernsAndJoinsNothingAcrossACharacterThatIsNotDrawn) {
  // The serif kerns a k after a z a pixel and a half further away: 18 pixels
  // and 13, where the z by itself is 16.
  EXPECT_EQ(Width("zk"), 4 * (18 + 13));
  EXPECT_EQ(Width("z\xE2\x81\xA0k"), 4 * (16 + 13));
  EXPECT_EQ(Width("z\xEF\xBB\xBFk"), 4 * (16 + 13));
  // An f and an i are one glyph of 20 pixels, and two glyphs of 11 and 12 with
  // a zero width non-joiner or a word joiner between them.
  EXPECT_EQ(Width("fi"), 4 * 20);
  EXPECT_EQ(Width("f\xE2\x80\x8Ci"), 4 * (11 + 12));
  EXPECT_EQ(Glyphs("f\xE2\x80\x8Ci"), (std::vector<std::pair<std::uint16_t, std::size_t>>{{45, 1}, {0, 4}, {48, 5}}));
  EXPECT_EQ(Width("f\xE2\x81\xA0i"), 4 * (11 + 12));
  // The measure joins the letters after one, starting there: an f, and then the
  // glyph for fi.
  EXPECT_EQ(Glyphs("f\xE2\x81\xA0"
                   "fi"),
            (std::vector<std::pair<std::uint16_t, std::size_t>>{{45, 1}, {0, 4}, {80, 6}}));
}

TEST(FaceMeasure, DoesNotDrawADefaultIgnorableCharacterThoughAFaceHasAGlyphForIt) {
  // A serif with glyphs for the word joiner and for U+FEFF, as some fonts have,
  // and a fallback with a glyph for a variation selector.
  ImageFace serif = bn::test::EmptyFace(0, 0);
  serif.glyphs['a'] = Block(40, 8, 10);
  serif.glyphs[0x2060] = Block(33, 4, 4);
  serif.glyphs[0xFEFF] = Block(35, 4, 4);
  ImageFace fallback = bn::test::EmptyFace(3, 0);
  fallback.glyphs[0xFE0E] = Block(37, 4, 4);
  const std::vector<std::uint8_t> image = FontImageBytes({serif, fallback});
  FontImage fonts;
  ASSERT_EQ(fonts.Open(image), FontStatus::kOk);
  FaceMeasure measure;
  measure.SetFace(0, fonts.Find(FaceRole::kSerif, 0, 20));
  measure.SetFallback(fonts.Find(FaceRole::kFallback, 0, 20));

  Glyph glyph;
  ASSERT_TRUE(measure.FaceOf(0).Find(0x2060, glyph));
  EXPECT_EQ(glyph.advance, 33);
  EXPECT_FALSE(measure.GlyphFor(0, 0x2060, glyph));
  EXPECT_FALSE(measure.GlyphFor(0, 0xFEFF, glyph));
  EXPECT_FALSE(measure.GlyphFor(0, 0xFE0E, glyph));
  // "a", a word joiner, U+FEFF, "a", a variation selector.
  const std::string_view text =
      "a\xE2\x81\xA0\xEF\xBB\xBF"
      "a\xEF\xB8\x8E";
  const std::array<std::uint8_t, 1> ends = {static_cast<std::uint8_t>(text.size())};
  std::array<std::uint16_t, 1> widths{};
  std::array<std::uint16_t, 1> hyphens{};
  measure.Measure(text, 0, ends, widths, hyphens);
  EXPECT_EQ(widths[0], 4 * (10 + 10));
}

TEST_F(FaceMeasureTest, MeasuresAByteThatIsNotUtf8AsTheReplacementCharacter) {
  // A continuation byte that begins no character, a truncated character, and an
  // overlong encoding: each byte is one replacement character. The replacement
  // character is 15 pixels wide.
  EXPECT_EQ(Width("a\x80"
                  "b"),
            4 * (10 + 15 + 10));
  EXPECT_EQ(Width("a\xC3"), 4 * (10 + 15));
  EXPECT_EQ(Width("\xC0\xAF"), 4 * (15 + 15));
  // Neither the italic nor the fallback has a replacement character, so the
  // italic's glyph 0 is used, of 9.5 pixels.
  EXPECT_EQ(Width("\xFF", 1), 4 * 10);
}

// ---- Small capitals ----

// A serif with the letters a to e of 10 pixels each, an A of 12, and small
// capitals of a to c of 13 pixels each. The serif kerns the second small
// capital a pixel closer to the first. A fallback with a small capital of d,
// which the serif lacks.
std::vector<std::uint8_t> SmallCapitalFaces() {
  ImageFace serif = bn::test::EmptyFace(0, 0);
  for (std::uint32_t letter = 'a'; letter <= 'e'; ++letter) {
    serif.glyphs[letter] = Block(40, 8, 10);
  }
  serif.glyphs['A'] = Block(48, 10, 13);
  for (std::uint32_t small = 0; small < 3; ++small) {
    serif.glyphs[bn::draw::kFirstSmallCapital + small] = Block(52, 10, 11);
  }
  serif.kerning[{bn::draw::kFirstSmallCapital, bn::draw::kFirstSmallCapital + 1}] = -4;
  ImageFace fallback = bn::test::EmptyFace(3, 0);
  fallback.glyphs[bn::draw::kFirstSmallCapital + 3] = Block(56, 10, 11);
  return FontImageBytes({serif, fallback});
}

// The width that the measure returns for a stretch in a style, in pixels.
std::uint32_t WidthIn(FaceMeasure& measure, std::string_view text, std::uint16_t style) {
  const std::array<std::uint8_t, 1> ends = {static_cast<std::uint8_t>(text.size())};
  std::array<std::uint16_t, 1> widths{};
  std::array<std::uint16_t, 1> hyphens{};
  measure.Measure(text, style, ends, widths, hyphens);
  return widths[0] / FaceMeasure::kUnitsToAPixel;
}

TEST(FaceMeasure, DrawsLowercaseLettersInSmallCapitalsAsTheFacesSmallCapitalsWhereItHasThem) {
  const std::vector<std::uint8_t> image = SmallCapitalFaces();
  FontImage fonts;
  ASSERT_EQ(fonts.Open(image), FontStatus::kOk);
  FaceMeasure measure;
  measure.SetFace(0, fonts.Find(FaceRole::kSerif, 0, 20));
  measure.SetFace(1, fonts.Find(FaceRole::kSerif, 0, 20));
  measure.SetFallback(fonts.Find(FaceRole::kFallback, 0, 20));
  EXPECT_FALSE(measure.SmallCapitalsOf(1));
  measure.SetSmallCapitals(1, true);
  EXPECT_TRUE(measure.SmallCapitalsOf(1));
  EXPECT_FALSE(measure.SmallCapitalsOf(0));
  // For a style past the last one, the call sets nothing and the query reports
  // false.
  measure.SetSmallCapitals(FaceMeasure::kMostStyles, true);
  EXPECT_FALSE(measure.SmallCapitalsOf(FaceMeasure::kMostStyles));

  Glyph glyph;
  ASSERT_TRUE(measure.GlyphFor(0, 'a', glyph));
  EXPECT_EQ(glyph.advance, 40);
  ASSERT_TRUE(measure.GlyphFor(1, 'a', glyph));
  EXPECT_EQ(glyph.advance, 52);
  // A letter that the face has no small capital for stays as it is written,
  // even though the fallback has one. A capital stays as it is.
  ASSERT_TRUE(measure.GlyphFor(1, 'd', glyph));
  EXPECT_EQ(glyph.advance, 40);
  ASSERT_TRUE(measure.GlyphFor(1, 'A', glyph));
  EXPECT_EQ(glyph.advance, 48);

  // The measure measures them that way: "abd" is three letters of 10 pixels as
  // written, and in small capitals 13, 13 less a pixel of kerning, and 10.
  EXPECT_EQ(WidthIn(measure, "abd", 0), 30U);
  EXPECT_EQ(WidthIn(measure, "abd", 1), 35U);
  // GlyphRun returns the same glyphs for drawing.
  GlyphRun run(measure, "Ab", 1);
  bool drawn = false;
  ASSERT_TRUE(run.Next(glyph, drawn));
  EXPECT_EQ(glyph.advance, 48);
  ASSERT_TRUE(run.Next(glyph, drawn));
  EXPECT_EQ(glyph.advance, 52);

  measure.SetSmallCapitals(1, false);
  EXPECT_EQ(WidthIn(measure, "abd", 1), 30U);
}

TEST(FaceMeasure, DrawsLowercaseLettersInSmallCapitalsAsCapitalsInAFaceThatHasNoSmallCapitals) {
  // A serif with the letters a to c of 10 pixels, a small capital of a of 11
  // and a C of 13; an italic with the same letters, no small capitals and an A
  // of 12; and a fallback with a small capital of a and a B of 11.
  ImageFace serif = bn::test::EmptyFace(0, 0);
  ImageFace italic = bn::test::EmptyFace(0, bn::draw::kItalic);
  for (std::uint32_t letter = 'a'; letter <= 'c'; ++letter) {
    serif.glyphs[letter] = Block(40, 8, 10);
    italic.glyphs[letter] = Block(40, 8, 10);
  }
  serif.glyphs[bn::draw::kFirstSmallCapital] = Block(44, 9, 9);
  serif.glyphs['C'] = Block(52, 10, 13);
  italic.glyphs['A'] = Block(48, 10, 13);
  ImageFace fallback = bn::test::EmptyFace(3, 0);
  fallback.glyphs[bn::draw::kFirstSmallCapital] = Block(36, 9, 9);
  fallback.glyphs['B'] = Block(44, 10, 13);
  const std::vector<std::uint8_t> image = FontImageBytes({serif, italic, fallback});
  FontImage fonts;
  ASSERT_EQ(fonts.Open(image), FontStatus::kOk);
  FaceMeasure measure;
  measure.SetFace(0, fonts.Find(FaceRole::kSerif, 0, 20));
  measure.SetFace(1, fonts.Find(FaceRole::kSerif, bn::draw::kItalic, 20));
  measure.SetFallback(fonts.Find(FaceRole::kFallback, 0, 20));
  measure.SetSmallCapitals(0, true);
  measure.SetSmallCapitals(1, true);

  // The serif has small capitals, so its c, which has none, stays as it is
  // written, although the serif has a C.
  Glyph glyph;
  ASSERT_TRUE(measure.GlyphFor(0, 'a', glyph));
  EXPECT_EQ(glyph.advance, 44);
  ASSERT_TRUE(measure.GlyphFor(0, 'c', glyph));
  EXPECT_EQ(glyph.advance, 40);
  // The italic has none: its a is its own A, its b the fallback's B, never the
  // fallback's small capital, and its c, which neither face has a capital of,
  // stays as it is written.
  ASSERT_TRUE(measure.GlyphFor(1, 'a', glyph));
  EXPECT_EQ(glyph.advance, 48);
  ASSERT_TRUE(measure.GlyphFor(1, 'b', glyph));
  EXPECT_EQ(glyph.advance, 44);
  ASSERT_TRUE(measure.GlyphFor(1, 'c', glyph));
  EXPECT_EQ(glyph.advance, 40);
  // The measure measures them that way, 12, 11 and 10 pixels, and outside
  // small capitals as they are written.
  EXPECT_EQ(WidthIn(measure, "abc", 1), 33U);
  measure.SetSmallCapitals(1, false);
  EXPECT_EQ(WidthIn(measure, "abc", 1), 30U);
  // A face set again is examined again.
  measure.SetSmallCapitals(0, true);
  measure.SetFace(0, fonts.Find(FaceRole::kSerif, bn::draw::kItalic, 20));
  ASSERT_TRUE(measure.GlyphFor(0, 'a', glyph));
  EXPECT_EQ(glyph.advance, 48);
}

// ---- Old-style figures ----

TEST(FaceMeasure, DrawsFiguresWithOldStyleFiguresAsTheFacesOldStyleFiguresWhereItHasThem) {
  // A serif with figures 0 to 2 of 10 pixels and old-style figures 0 and 1 of 9
  // pixels, and a fallback with an old-style 2, which the serif lacks.
  ImageFace serif = bn::test::EmptyFace(0, 0);
  for (std::uint32_t figure = '0'; figure <= '2'; ++figure) {
    serif.glyphs[figure] = Block(40, 8, 10);
  }
  for (std::uint32_t figure = 0; figure < 2; ++figure) {
    serif.glyphs[bn::draw::kFirstOldstyleFigure + figure] = Block(36, 7, 8);
  }
  serif.glyphs[bn::draw::kFirstSmallCapital] = Block(52, 10, 11);
  serif.glyphs['a'] = Block(40, 8, 10);
  ImageFace fallback = bn::test::EmptyFace(3, 0);
  fallback.glyphs[bn::draw::kFirstOldstyleFigure + 2] = Block(56, 10, 11);
  const std::vector<std::uint8_t> image = FontImageBytes({serif, fallback});
  FontImage fonts;
  ASSERT_EQ(fonts.Open(image), FontStatus::kOk);
  FaceMeasure measure;
  measure.SetFace(0, fonts.Find(FaceRole::kSerif, 0, 20));
  measure.SetFace(1, fonts.Find(FaceRole::kSerif, 0, 20));
  measure.SetFallback(fonts.Find(FaceRole::kFallback, 0, 20));
  EXPECT_FALSE(measure.OldstyleFiguresOf(1));
  measure.SetOldstyleFigures(1, true);
  EXPECT_TRUE(measure.OldstyleFiguresOf(1));
  EXPECT_FALSE(measure.OldstyleFiguresOf(0));
  measure.SetOldstyleFigures(FaceMeasure::kMostStyles, true);
  EXPECT_FALSE(measure.OldstyleFiguresOf(FaceMeasure::kMostStyles));
  // Each setting is independent of the other: a style can have small capitals
  // and old-style figures together, and either can then be turned off alone.
  EXPECT_FALSE(measure.SmallCapitalsOf(1));
  measure.SetSmallCapitals(1, true);
  EXPECT_TRUE(measure.SmallCapitalsOf(1));
  EXPECT_TRUE(measure.OldstyleFiguresOf(1));

  Glyph glyph;
  ASSERT_TRUE(measure.GlyphFor(0, '0', glyph));
  EXPECT_EQ(glyph.advance, 40);
  ASSERT_TRUE(measure.GlyphFor(1, '0', glyph));
  EXPECT_EQ(glyph.advance, 36);
  ASSERT_TRUE(measure.GlyphFor(1, 'a', glyph));
  EXPECT_EQ(glyph.advance, 52);
  // A figure that the face has no old-style figure for stays as it is written,
  // even though the fallback has one.
  ASSERT_TRUE(measure.GlyphFor(1, '2', glyph));
  EXPECT_EQ(glyph.advance, 40);
  // The measure measures them that way: "012" is three figures of 10 pixels as
  // written, and 9, 9 and 10 with old-style figures.
  EXPECT_EQ(WidthIn(measure, "012", 0), 30U);
  EXPECT_EQ(WidthIn(measure, "012", 1), 28U);

  measure.SetSmallCapitals(1, false);
  EXPECT_TRUE(measure.OldstyleFiguresOf(1));
  ASSERT_TRUE(measure.GlyphFor(1, 'a', glyph));
  EXPECT_EQ(glyph.advance, 40);
  measure.SetOldstyleFigures(1, false);
  EXPECT_FALSE(measure.OldstyleFiguresOf(1));
  EXPECT_EQ(WidthIn(measure, "012", 1), 30U);
}

TEST_F(FaceMeasureTest, MeasuresAStyleWithNoFaceOfItsOwnAsStyleZero) {
  EXPECT_EQ(measure_.FaceOf(2).Style(), 0);
  EXPECT_EQ(Width("abc", 2), 4 * (10 + 10 + 11));
  EXPECT_EQ(measure_.SpaceWidth(7), 4 * 5);
  // A style past the last possible one uses style 0 as well, up to the styles
  // that stand for pictures.
  measure_.SetFace(FaceMeasure::kMostStyles, fonts_.Find(FaceRole::kSerif, bn::draw::kItalic, 20));
  EXPECT_EQ(Width("abc", static_cast<std::uint16_t>(FaceMeasure::kMostStyles)), 4 * (10 + 10 + 11));
  EXPECT_EQ(Width("abc", bn::layout::kPictureStyle - 1), 4 * (10 + 10 + 11));
}

TEST_F(FaceMeasureTest, MeasuresEachByteInAPictureStyleAsAPictureAsWideAsTheStyleStates) {
  const std::uint16_t picture = bn::layout::PictureStyle(4 * 23);
  EXPECT_EQ(Width("\x1A", picture), 4 * 23);
  // Two pictures side by side, a byte that continues a character, which has no
  // width, and any other byte, which is a picture too.
  EXPECT_EQ(Width("\x1A\x1A", picture), 4 * 46);
  EXPECT_EQ(Width("\x1A\x80\x80", picture), 4 * 23);
  EXPECT_EQ(Width("a", picture), 4 * 23);
  // Each piece is as wide as its own pictures, and nothing is shown after
  // them or added at a line's end.
  const std::array<std::uint8_t, 3> ends = {1, 3, 4};
  std::array<std::uint16_t, 3> widths{};
  std::array<std::uint16_t, 3> hyphens = {1, 1, 1};
  std::array<std::uint16_t, 3> lineEnds = {1, 1, 1};
  measure_.Measure("\x1A\x1A\x80\x1A", picture, ends, widths, hyphens, lineEnds);
  EXPECT_EQ(widths, (std::array<std::uint16_t, 3>{4 * 23, 4 * 23, 4 * 23}));
  EXPECT_EQ(hyphens, (std::array<std::uint16_t, 3>{}));
  EXPECT_EQ(lineEnds, (std::array<std::uint16_t, 3>{}));
  // A space in such a style is as wide as in style 0, but the style does not
  // rise with style 0.
  EXPECT_EQ(measure_.SpaceWidth(picture), measure_.SpaceWidth(0));
  measure_.SetRise(0, 5);
  EXPECT_EQ(measure_.RiseOf(picture), 0);
  // The widest picture that a style stands for, and many of them, which the
  // width holds as it holds the widest text.
  EXPECT_EQ(bn::layout::PictureWidth(bn::layout::PictureStyle(0xFFFF)), bn::layout::kWidestPicture);
  EXPECT_EQ(Width(std::string(8, '\x1A'), bn::layout::PictureStyle(0xFFFF)), 4 * FaceMeasure::kMostPixels);
}

TEST_F(FaceMeasureTest, KeepsAStylesRiseAsSetAndMeasuresTheStyleAsOnTheBaseline) {
  const std::uint32_t before = Width("abc", 1);
  EXPECT_EQ(measure_.RiseOf(1), 0);
  measure_.SetRise(1, 9);
  measure_.SetRise(0, -4);
  EXPECT_EQ(measure_.RiseOf(1), 9);
  EXPECT_EQ(measure_.RiseOf(0), -4);
  EXPECT_EQ(Width("abc", 1), before);
  // A style with no face has style 0's rise, whatever its own rise was set to.
  // A rise set for a style past the last possible one is not stored at all.
  measure_.SetRise(2, 30);
  EXPECT_EQ(measure_.RiseOf(2), -4);
  measure_.SetRise(FaceMeasure::kMostStyles, 30);
  EXPECT_EQ(measure_.RiseOf(static_cast<std::uint16_t>(FaceMeasure::kMostStyles)), -4);
}

TEST_F(FaceMeasureTest, AddsAStylesLetterSpacingAfterEachCharacterTheLastIncluded) {
  EXPECT_EQ(measure_.LetterSpacingOf(0), 0);
  measure_.SetLetterSpacing(0, 3);
  EXPECT_EQ(measure_.LetterSpacingOf(0), 3);
  // An h is 12 pixels wide, a y 16 and a p 14; a k is 13 by itself and 12
  // before a z, which is 16.
  EXPECT_EQ(Width("hyph"), 4 * (12 + 16 + 14 + 12 + (4 * 3)));
  EXPECT_EQ(Width("kz"), 4 * (12 + 16 + (2 * 3)));
  const Measured measured = Pieces("hyph", {2});
  EXPECT_EQ(measured.widths, (std::vector<std::uint32_t>{12 + 16 + 6, 14 + 12 + 6}));
  // A hyphen of 7 pixels has the spacing after it too, and so has a space of 5.
  EXPECT_EQ(measured.hyphens, (std::vector<std::uint32_t>{7 + 3, 7 + 3}));
  EXPECT_EQ(measure_.SpaceWidth(0), 4 * (5 + 3));
  // The other style has none, and one that does not exist has none to set.
  EXPECT_EQ(measure_.LetterSpacingOf(1), 0);
  EXPECT_EQ(Width("abc", 1), 4 * (13 + 13 + 13));
  measure_.SetLetterSpacing(FaceMeasure::kMostStyles, 3);
  EXPECT_EQ(measure_.LetterSpacingOf(FaceMeasure::kMostStyles), 0);
  // Characters may stand closer together, but the pen never goes back.
  measure_.SetLetterSpacing(0, -2);
  EXPECT_EQ(Width("hyph"), 4 * (10 + 14 + 12 + 10));
  EXPECT_EQ(Width("kk"), 4 * (0 + 11));
  measure_.SetLetterSpacing(0, -14);
  EXPECT_EQ(Width("hyph"), 4 * (0 + 2 + 0 + 0));
  EXPECT_EQ(measure_.SpaceWidth(0), 0);
}

TEST_F(FaceMeasureTest, JoinsNoLettersInAStyleWithLetterSpacing) {
  using Run = std::vector<std::pair<std::uint16_t, std::size_t>>;
  EXPECT_EQ(Glyphs("office"), (Run{{54, 1}, {110, 4}, {42, 5}, {44, 6}}));
  for (const std::int16_t spacing : {std::int16_t{1}, std::int16_t{-1}}) {
    measure_.SetLetterSpacing(0, spacing);
    EXPECT_FALSE(measure_.Joins(0)) << spacing;
    EXPECT_TRUE(measure_.Joins(1)) << spacing;
    EXPECT_EQ(Glyphs("office"), (Run{{54, 1}, {45, 2}, {45, 3}, {48, 4}, {42, 5}, {44, 6}})) << spacing;
  }
  measure_.SetLetterSpacing(0, 0);
  EXPECT_EQ(Glyphs("fi"), (Run{{80, 2}}));
}

TEST_F(FaceMeasureTest, PutsNoLetterSpacingBetweenALetterAndItsMarkNorInsideAGap) {
  measure_.SetLetterSpacing(0, 4);
  Glyph letter;
  ASSERT_TRUE(measure_.GlyphFor(0, 'h', letter));
  Glyph mark = letter;
  mark.advance = 0;
  EXPECT_EQ(measure_.PenStep(0, letter, letter), 12 + 4);
  EXPECT_EQ(measure_.PenStep(0, letter, mark), 12);
  EXPECT_EQ(measure_.PenStep(0, mark, letter), 0 + 4);
  EXPECT_EQ(measure_.PenStep(0, mark), 0 + 4);
  // A gap of several blank characters is wider by the spacing once, after its
  // last, and the letter before it has its own.
  Glyph blank;
  ASSERT_TRUE(measure_.GlyphFor(0, ' ', blank));
  EXPECT_EQ(measure_.PenStep(0, letter, blank), 12 + 4);
  EXPECT_EQ(measure_.PenStep(0, blank, blank), 5);
  EXPECT_EQ(measure_.PenStep(0, blank, letter), 5 + 4);
  EXPECT_EQ(measure_.PenStep(0, blank), 5 + 4);
}

TEST_F(FaceMeasureTest, MeasuresNothingWithNoFaces) {
  FaceMeasure none;
  const std::array<std::uint8_t, 1> ends = {3};
  std::array<std::uint16_t, 1> widths = {7};
  std::array<std::uint16_t, 1> hyphens = {7};
  none.Measure("abc", 0, ends, widths, hyphens);
  EXPECT_EQ(widths[0], 0);
  EXPECT_EQ(hyphens[0], 0);
  EXPECT_EQ(none.SpaceWidth(0), 0);
  Glyph glyph;
  EXPECT_FALSE(none.GlyphFor(0, 'a', glyph));
  EXPECT_FALSE(none.HyphenGlyph(0, glyph));
}

TEST_F(FaceMeasureTest, LimitsAPieceTooWideForSixteenBitsToTheMostPixels) {
  // 255 letters of 75 pixels each are more quarters of a pixel than 16 bits can
  // hold.
  ImageFace wide;
  wide.glyphs['w'] = Block(300, 60, 10);
  const std::vector<std::uint8_t> image = FontImageBytes({wide});
  FontImage fonts;
  ASSERT_EQ(fonts.Open(image), FontStatus::kOk);
  FaceMeasure measure;
  measure.SetFace(0, fonts.FaceAt(0));
  const std::string text(255, 'w');
  const std::array<std::uint8_t, 2> ends = {200, 255};
  std::array<std::uint16_t, 2> widths{};
  measure.Measure(text, 0, ends, widths, hyphens_);
  EXPECT_EQ(widths[0], 60000);
  EXPECT_EQ(widths[1], 55 * 300);
  const std::array<std::uint8_t, 1> whole = {255};
  std::array<std::uint16_t, 1> one{};
  measure.Measure(text, 0, whole, one, hyphens_);
  EXPECT_EQ(one[0], 4 * FaceMeasure::kMostPixels);
  EXPECT_EQ(one[0], 0xFFFC);
}

TEST_F(FaceMeasureTest, StopsAtTheEndOfTheTextWhereverThePiecesEnd) {
  const std::array<std::uint8_t, 3> ends = {2, 200, 255};
  std::array<std::uint16_t, 3> widths = {1, 1, 1};
  measure_.Measure("abc", 0, ends, widths, hyphens_);
  EXPECT_EQ(widths, (std::array<std::uint16_t, 3>{4 * (10 + 10), 4 * 11, 0}));
  // Measure() fills no more widths than the span it receives has room for.
  std::array<std::uint16_t, 1> one = {1};
  measure_.Measure("abc", 0, ends, one, hyphens_);
  EXPECT_EQ(one[0], 4 * (10 + 10));
  // The measure ignores the text past the last piece's end: it does not kern a
  // k with a z there, or join an f with an i.
  const std::array<std::uint8_t, 1> first = {1};
  measure_.Measure("kz", 0, first, one, hyphens_);
  EXPECT_EQ(one[0], 4 * 13);
  measure_.Measure("fi", 0, first, one, hyphens_);
  EXPECT_EQ(one[0], 4 * 11);
  // Nor does it write a hyphen width where the span has no room for one.
  std::array<std::uint16_t, 3> three = {1, 1, 1};
  std::array<std::uint16_t, 3> few = {1, 1, 1};
  measure_.Measure("abc", 0, ends, three, std::span<std::uint16_t>(few).first(1));
  EXPECT_EQ(few, (std::array<std::uint16_t, 3>{4 * 7, 1, 1}));
}

TEST_F(FaceMeasureTest, KernsTheLastLetterBeforeAHyphenWithTheHyphenAndNotWithWhatFollows) {
  // The pieces "kz" and "k". On one line, the z is 18 pixels wide before the k,
  // and its piece counts that. Where a line ends between them, the z has the
  // hyphen after it, which it is not kerned with: the z's own 16 pixels and the
  // hyphen's 7. So the hyphen width there is 5: the 23 pixels that the line has
  // after its k, less the 18.
  const Measured apart = Pieces("kzk", {2});
  EXPECT_EQ(apart.widths, (std::vector<std::uint32_t>{12 + 18, 13}));
  EXPECT_EQ(apart.hyphens, (std::vector<std::uint32_t>{16 + 7 - 18, 7}));
  // The pieces "af" and "ar". An f is 11 pixels wide, and 10 before a hyphen,
  // which the serif kerns a pixel and a half closer. The hyphen width there is
  // 6, and is the same where the f ends the stretch.
  const Measured nearer = Pieces("afar", {2});
  EXPECT_EQ(nearer.widths, (std::vector<std::uint32_t>{10 + 11, 10 + 14}));
  EXPECT_EQ(nearer.hyphens, (std::vector<std::uint32_t>{6, 7}));
  EXPECT_EQ(Pieces("af", {}).hyphens, (std::vector<std::uint32_t>{6}));
  // The measure kerns nothing across a character that is not drawn, a hyphen no
  // more than a letter: an f, a soft hyphen, and the end of the stretch.
  EXPECT_EQ(Pieces("af\xC2\xAD", {}).hyphens, (std::vector<std::uint32_t>{7}));
}

TEST_F(FaceMeasureTest, CountsALineThatEndsWithNothingShownWithItsLastLettersOwnStep) {
  // The pieces "kz" and "k". Where a line ends between them with nothing shown,
  // the z moves by its own 16 pixels, not the 18 it has before the k: the line
  // is narrower than its piece, and the measure counts it as wide as its piece.
  const Measured apart = Pieces("kzk", {2});
  EXPECT_EQ(apart.widths, (std::vector<std::uint32_t>{12 + 18, 13}));
  EXPECT_EQ(apart.lineEnds, (std::vector<std::uint32_t>{0, 0}));
  // A line that ends after "kz" is as wide as "kz" measured by itself, or the
  // width of its pieces where that is wider, whatever follows.
  const std::uint32_t kz = Pieces("kz", {}).widths[0];
  EXPECT_EQ(std::max(kz, apart.widths[0]), apart.widths[0] + apart.lineEnds[0]);
  // The pieces "ok" and "z". A k is wider by itself than before a z, which the
  // serif kerns closer: the line end adds what the k gains.
  const Measured closer = Pieces("okz", {2});
  const std::uint32_t ok = Pieces("ok", {}).widths[0];
  EXPECT_GT(ok, closer.widths[0]);
  EXPECT_EQ(closer.widths[0] + closer.lineEnds[0], ok);
}

TEST_F(FaceMeasureTest, GoesThroughAStretchAGlyphAtATimeWithItsLettersJoined) {
  using G = std::vector<std::pair<std::uint16_t, std::size_t>>;
  // An o, the glyph for two f's and an i, a c and an e.
  EXPECT_EQ(Glyphs("office"), (G{{54, 1}, {110, 4}, {42, 5}, {44, 6}}));
  EXPECT_EQ(Glyphs("fi"), (G{{80, 2}}));
  EXPECT_EQ(Glyphs("off"), (G{{54, 1}, {78, 3}}));
  EXPECT_EQ(Glyphs("fl"), (G{{84, 2}}));
  // Two f's and an l are the glyph for two f's and then an l by itself:
  // GlyphRun uses the first of the face's ligatures that fits, and then
  // examines what follows it afresh.
  EXPECT_EQ(Glyphs("ffl"), (G{{78, 2}, {51, 3}}));
  // Three f's and an i are two f's and then an f and an i.
  EXPECT_EQ(Glyphs("fffi"), (G{{78, 2}, {80, 4}}));
  EXPECT_EQ(Glyphs("fif"), (G{{80, 2}, {45, 3}}));
  EXPECT_EQ(Glyphs("f"), (G{{45, 1}}));
  EXPECT_EQ(Glyphs(""), G{});
  // Nothing is joined across a character that is not drawn.
  EXPECT_EQ(Glyphs("f\xC2\xADi"), (G{{45, 1}, {0, 3}, {48, 4}}));
  EXPECT_EQ(Glyphs("f\xE2\x80\x8B"
                   "f"),
            (G{{45, 1}, {0, 4}, {45, 5}}));
  // Nor is a letter joined with what follows it when that is not a character: a
  // byte that begins no character is drawn with the replacement character's
  // glyph.
  EXPECT_EQ(Glyphs("f\xFFi"), (G{{45, 1}, {60, 2}, {48, 3}}));
  // The character U+FB01 itself is its own glyph.
  EXPECT_EQ(Glyphs("\xEF\xAC\x81"), (G{{80, 3}}));
}

TEST_F(FaceMeasureTest, JoinsLettersAsTheFaceThatDrawsThemDoes) {
  using G = std::vector<std::pair<std::uint16_t, std::size_t>>;
  // The italic joins an f and an i, and not two f's.
  EXPECT_EQ(Glyphs("fi", 1), (G{{90, 2}}));
  EXPECT_EQ(Glyphs("ffi", 1), (G{{55, 1}, {90, 3}}));
  EXPECT_TRUE(measure_.Joins(0));
  EXPECT_TRUE(measure_.Joins(1));
  // The fallback face joins the glyphs it supplies as it joins its own, in
  // either style: a delta and an epsilon.
  EXPECT_EQ(Glyphs("\xCE\xB4\xCE\xB5"), (G{{70, 4}}));
  EXPECT_EQ(Glyphs("\xCE\xB4\xCE\xB5", 1), (G{{70, 4}}));
  EXPECT_EQ(Glyphs("\xCE\xB5\xCE\xB4"), (G{{44, 2}, {44, 4}}));
  // A letter of the style's own and one the fallback lent are not joined:
  // the fallback has an f and an i of its own, which it would join, and
  // neither is used.
  EXPECT_EQ(Glyphs("f\xCE\xB5"), (G{{45, 1}, {44, 3}}));
  // Without the fallback face, its letters become the style's glyph for a
  // missing character, and are not joined.
  measure_.SetFallback({});
  EXPECT_EQ(Glyphs("\xCE\xB4\xCE\xB5"), (G{{36, 2}, {36, 4}}));
  // A face that joins nothing: the serif's letters without its ligatures.
  ImageFace plain;
  plain.glyphs['f'] = Block(45, 8, 10);
  plain.glyphs['i'] = Block(48, 8, 10);
  const std::vector<std::uint8_t> image = FontImageBytes({plain});
  FontImage fonts;
  ASSERT_EQ(fonts.Open(image), FontStatus::kOk);
  FaceMeasure measure;
  measure.SetFace(0, fonts.FaceAt(0));
  EXPECT_FALSE(measure.Joins(0));
  GlyphRun run(measure, "fi", 0);
  Glyph glyph;
  bool drawn = false;
  ASSERT_TRUE(run.Next(glyph, drawn));
  EXPECT_EQ(glyph.advance, 45);
  EXPECT_EQ(run.At(), 1U);
  // With a fallback face that joins letters, the glyphs it supplies are still
  // joined.
  measure.SetFallback(fonts_.Find(FaceRole::kFallback, 0, 20));
  EXPECT_TRUE(measure.Joins(0));
  GlyphRun lent(measure, "\xCE\xB4\xCE\xB5", 0);
  ASSERT_TRUE(lent.Next(glyph, drawn));
  EXPECT_EQ(glyph.advance, 70);
  EXPECT_EQ(lent.At(), 4U);
}

TEST_F(FaceMeasureTest, FindsAStylesHyphenAndWhatItJoinsAgainWhenAFaceIsSet) {
  // Each style has its own hyphen, whichever style the measure measures first.
  // The serif's hyphen width is 7 pixels after a k. The italic's hyphen is as
  // wide, and the italic kerns it two pixels closer to its k, which it does
  // with no glyph of another face.
  EXPECT_EQ(Pieces("ak", {}, 0).hyphens, (std::vector<std::uint32_t>{7}));
  EXPECT_EQ(Pieces("ak", {}, 1).hyphens, (std::vector<std::uint32_t>{5}));
  EXPECT_EQ(Pieces("ak", {}, 0).hyphens, (std::vector<std::uint32_t>{7}));
  // The italic's hyphen is its hyphen-minus, which it does not kern with an f:
  // 7 pixels after an f of 14. The serif kerns its hyphen a pixel and a half
  // closer to its f.
  EXPECT_EQ(Pieces("af", {}, 1).hyphens, (std::vector<std::uint32_t>{7}));
  EXPECT_EQ(Width("ff", 1), 4 * (14 + 14));
  // Once the serif is set as that style's face, text in the style uses the
  // serif's hyphen and the serif's ligature for two f's.
  measure_.SetFace(1, fonts_.Find(FaceRole::kSerif, 0, 20));
  EXPECT_EQ(Pieces("af", {}, 1).hyphens, (std::vector<std::uint32_t>{6}));
  EXPECT_EQ(Width("ff", 1), 4 * 20);
  // The same holds for the fallback: a delta and an epsilon are joined while
  // there is a fallback face, and are two of the style's glyphs for a missing
  // character when there is none.
  EXPECT_EQ(Width("\xCE\xB4\xCE\xB5"), 4 * 18);
  measure_.SetFallback({});
  EXPECT_EQ(Width("\xCE\xB4\xCE\xB5"), 4 * (9 + 9));
  measure_.SetFallback(fonts_.Find(FaceRole::kFallback, 0, 20));
  EXPECT_EQ(Width("\xCE\xB4\xCE\xB5"), 4 * 18);
  // The bits of the glyphs that may begin a ligature: the serif's f and the
  // fallback's delta, and for the italic its own f and the delta.
  Glyph f;
  Glyph delta;
  ASSERT_TRUE(measure_.GlyphFor(0, 'f', f));
  ASSERT_TRUE(measure_.GlyphFor(0, 0x3B4, delta));
  EXPECT_EQ(measure_.JoinMarks(0), (std::uint64_t{1} << f.index) | (std::uint64_t{1} << delta.index));
  EXPECT_EQ(measure_.JoinMarks(7), measure_.JoinMarks(0));
  measure_.SetFallback({});
  EXPECT_EQ(measure_.JoinMarks(0), std::uint64_t{1} << f.index);
}

// Supplies only line metrics, and counts the requests. The advance of the
// space, in quarter pixels, equals the size of the face in pixels.
class SpaceSource final : public bn::layout::RunFaceSource {
 public:
  bool ready = true;
  unsigned asked = 0;

  bn::draw::LineMetrics Metrics(bn::draw::FaceId, std::uint16_t pixels) noexcept override {
    ++asked;
    return ready ? bn::draw::LineMetrics{.height = pixels, .spaceAdvance = pixels} : bn::draw::LineMetrics{};
  }
  bn::layout::BodyRange BodySizes(bn::draw::FamilyId) const noexcept override { return {}; }
  std::uint32_t LayoutChecksum(std::uint32_t) const noexcept override { return 0; }
  std::uint32_t Unavailable() const noexcept override { return 0; }
  bn::layout::BodyRange RunSizes() const noexcept override { return {}; }
  bn::draw::FaceId Resolve(bn::draw::FaceId id) const noexcept override { return id; }
  bool Placeholder(bn::draw::FaceId, std::uint16_t, Glyph&) noexcept override { return false; }
  void Prefetch(bn::draw::FaceId, std::uint16_t, std::string_view, bn::draw::LetterForms) noexcept override {}
  bn::draw::Face ForRun(bn::draw::FaceId, std::uint16_t, std::string_view, bn::draw::LetterForms,
                        bn::draw::Face*) noexcept override {
    return {};
  }
};

TEST_F(FaceMeasureTest, AsksOnceForTheSpaceOfEachRunFace) {
  SpaceSource source;
  measure_.UseRunFaces(source);
  measure_.SetRunFace(0, {{FaceRole::kSerif}}, 28);
  measure_.SetRunFace(1, {{FaceRole::kSerif}}, 40);
  for (int i = 0; i < 3; ++i) {
    EXPECT_EQ(measure_.SpaceWidth(0), 4 * 7);
    EXPECT_EQ(measure_.SpaceWidth(1), 4 * 10);
  }
  EXPECT_EQ(source.asked, 2U);
  measure_.SetLetterSpacing(0, 3);
  EXPECT_EQ(measure_.SpaceWidth(0), 4 * (7 + 3));
  measure_.SetRunFace(0, {{FaceRole::kSerif}}, 32);
  EXPECT_EQ(measure_.SpaceWidth(0), 4 * (8 + 3));
  EXPECT_EQ(measure_.SpaceWidth(1), 4 * 10);
  EXPECT_EQ(source.asked, 3U);
  // An installed face supplies its own space, so the source gets no request.
  measure_.SetFace(0, fonts_.Find(FaceRole::kSerif, 0, 20));
  EXPECT_EQ(measure_.SpaceWidth(0), 4 * (5 + 3));
  EXPECT_EQ(source.asked, 3U);
}

TEST_F(FaceMeasureTest, AsksAgainForASpaceThatTheSourceCouldNotSupply) {
  SpaceSource source;
  source.ready = false;
  measure_.UseRunFaces(source);
  measure_.SetRunFace(0, {{FaceRole::kSerif}}, 28);
  EXPECT_EQ(measure_.SpaceWidth(0), 4 * 5);
  source.ready = true;
  EXPECT_EQ(measure_.SpaceWidth(0), 4 * 7);
  EXPECT_EQ(source.asked, 2U);
}

TEST_F(FaceMeasureTest, MeasuresAWordWithItsLettersJoined) {
  // In pixels an o is 14, the glyph for two f's and an i 28, a c and an e
  // 11 each.
  EXPECT_EQ(Width("office"), 4 * (14 + 28 + 11 + 11));
  // The glyph for an f and an i is 20, and 19 before a c.
  EXPECT_EQ(Width("fi"), 4 * 20);
  EXPECT_EQ(Width("fic"), 4 * (19 + 11));
  // Two f's 20, an l 13, an i 12, an n 13.
  EXPECT_EQ(Width("offline"), 4 * (14 + 20 + 13 + 12 + 13 + 11));
  // The measure counts a ligature in the piece where it begins when no line
  // ends inside it, so the pieces add up to the word.
  const Measured cut = Pieces("office", {1, 4});
  EXPECT_EQ(cut.widths, (std::vector<std::uint32_t>{14, 28, 11 + 11}));
  // In the italic, an f is 14 pixels wide and the glyph for fi 22.5.
  EXPECT_EQ(Width("ffi", 1), 4 * (14 + 23));
}

TEST_F(FaceMeasureTest, CountsAWordCutInsideALigatureAsEachOfItsLinesIsDrawn) {
  // The pieces "of" and "fice". The whole word is 64 pixels: 14, 28, 11 and 11.
  // Where a line ends between its f's, the second line is the glyph for an f
  // and an i, 19 pixels before the c, and then the c and the e: 41 pixels. The
  // second piece receives those 41, and the first piece the other 23. The first
  // line is an o, an f of 10 pixels before its hyphen, and the hyphen's 7: 31
  // pixels, so the hyphen width there is 8 more than the piece.
  const Measured between = Pieces("office", {2});
  EXPECT_EQ(between.widths, (std::vector<std::uint32_t>{23, 41}));
  EXPECT_EQ(between.hyphens, (std::vector<std::uint32_t>{8, 7}));
  // The pieces "off" and "ice". The second line is three letters of 12, 11 and
  // 11 pixels, and the first line is an o, the glyph for two f's of 20 pixels,
  // and the hyphen.
  const Measured after = Pieces("office", {3});
  EXPECT_EQ(after.widths, (std::vector<std::uint32_t>{64 - 34, 34}));
  EXPECT_EQ(after.hyphens, (std::vector<std::uint32_t>{14 + 20 + 7 - 30, 7}));
  // Cut at both places, the pieces from either cut onward are as wide as the
  // text from that cut onward is drawn.
  const Measured both = Pieces("office", {2, 3});
  EXPECT_EQ(both.widths, (std::vector<std::uint32_t>{23, 7, 34}));
  EXPECT_EQ(both.hyphens, (std::vector<std::uint32_t>{8, 11, 7}));
  // A line that begins inside the ligature that its first letter would be part
  // of.
  EXPECT_EQ(Pieces("ffi", {1}).widths, (std::vector<std::uint32_t>{28 - 20, 20}));
  EXPECT_EQ(Pieces("ffi", {1}).hyphens, (std::vector<std::uint32_t>{10 + 7 - 8, 7}));
}

TEST_F(FaceMeasureTest, FindsTheGlyphsAfterACutAfreshUntilTheyMatchThoseOfTheWholeWord) {
  // The pieces "of" and "fline". The whole word is an o, the glyph for two f's,
  // and then an l, an i, an n and an e: 83 pixels. From the cut onward, it is
  // the glyph for an f and an l, of 21 pixels, which ends one letter past the
  // end of the glyph for two f's, and then the same i, n and e: 57 pixels.
  const Measured cut = Pieces("offline", {2});
  EXPECT_EQ(cut.widths, (std::vector<std::uint32_t>{83 - 57, 57}));
  EXPECT_EQ(cut.hyphens, (std::vector<std::uint32_t>{14 + 10 + 7 - 26, 7}));
  // Nine f's are four glyphs for two f's and then an f, 91 pixels, and from the
  // first cut onward four glyphs for two f's: the two sequences of glyphs match
  // only at the end.
  const Measured nine = Pieces("fffffffff", {1});
  EXPECT_EQ(nine.widths, (std::vector<std::uint32_t>{91 - 80, 80}));
}

TEST_F(FaceMeasureTest, StopsLookingForAMatchAfterItsGlyphLimitAndCountsTheTextAfterTheCutNoNarrowerThanItIs) {
  // Thirty f's are fifteen glyphs for two f's, 300 pixels. From a cut after the
  // first f, they are fourteen such glyphs and an f, 291 pixels, and the two
  // sequences do not match before the end. After kMostGlyphsApart glyphs, the
  // measure counts the whole of the ligature that contains the cut in the piece
  // after the cut, and assigns the piece before the cut no width. That piece's
  // hyphen width still makes the line that ends there as wide as it is drawn:
  // an f and a hyphen.
  const std::string text(30, 'f');
  const Measured cut = Pieces(text, {1});
  EXPECT_EQ(cut.widths, (std::vector<std::uint32_t>{0, 300}));
  EXPECT_EQ(cut.hyphens, (std::vector<std::uint32_t>{10 + 7, 7}));
  // Cut between every two letters, the pieces still add up to the whole.
  std::vector<std::size_t> every;
  every.reserve(text.size());
  for (std::size_t at = 1; at < text.size(); ++at) {
    every.push_back(at);
  }
  const Measured all = Pieces(text, every);
  std::uint32_t sum = 0;
  for (const std::uint32_t width : all.widths) {
    sum += width;
  }
  EXPECT_EQ(sum, 300U);
  // A cut that is not inside a ligature adds nothing: after two f's, the rest
  // has the same glyphs as in the whole word.
  EXPECT_EQ(Pieces(text, {2}).widths, (std::vector<std::uint32_t>{20, 280}));
  // For nine f's, the two sequences match at the end after eight glyphs, which
  // is as many as the measure examines. Ten f's would take nine, so the
  // measure gives up on them.
  EXPECT_EQ(Pieces("ffffffffff", {1}).widths, (std::vector<std::uint32_t>{0, 100}));
  // The piece still counts what comes before the ligature: an o of 14 pixels
  // before the thirty f's.
  const Measured after = Pieces("o" + text, {2});
  EXPECT_EQ(after.widths, (std::vector<std::uint32_t>{14, 300}));
  EXPECT_EQ(after.hyphens, (std::vector<std::uint32_t>{10 + 7, 7}));
}

// The serif's letters laid out in a simple way that shares no code with the
// measure. A glyph is a number, either its letter's or one made up for a
// ligature, with the range of bytes of the text that it stands for.
struct PlainGlyph {
  std::uint32_t glyph = 0;
  std::size_t begin = 0;
  std::size_t end = 0;
  bool operator==(const PlainGlyph&) const = default;
};

constexpr std::uint32_t kPlainFfi = 1;
constexpr std::uint32_t kPlainFf = 2;
constexpr std::uint32_t kPlainFi = 0xFB01;
constexpr std::uint32_t kPlainFl = 0xFB02;
constexpr std::uint32_t kPlainHyphen = 0x2010;

std::uint32_t PlainAdvance(std::uint32_t glyph) {
  switch (glyph) {
    case kPlainFfi:
      return 110;
    case kPlainFf:
      return 78;
    case kPlainFi:
      return 80;
    case kPlainFl:
      return 84;
    case kPlainHyphen:
      return 26;
    case '-':
      return 24;
    default:
      return 40 + glyph - 'a';
  }
}

int PlainKerning(std::uint32_t first, std::uint32_t second) {
  static const std::map<std::pair<std::uint32_t, std::uint32_t>, int> kPairs = {
      {{'q', 'u'}, -2}, {{'k', 'z'}, -1},      {{'z', 'k'}, 6},          {{'k', 'k'}, -60},
      {{'-', 'k'}, -8}, {{kPlainFi, 'c'}, -4}, {{'f', kPlainHyphen}, -6}};
  const auto found = kPairs.find({first, second});
  return found == kPairs.end() ? 0 : found->second;
}

// The glyphs of `text` from byte `from` up to `end`, with that text laid out by
// itself.
std::vector<PlainGlyph> PlainGlyphs(std::string_view text, std::size_t from, std::size_t end, bool joins = true) {
  std::vector<PlainGlyph> glyphs;
  std::size_t at = from;
  while (at < end) {
    const std::string_view rest = text.substr(at, end - at);
    const auto joined = [&](std::string_view letters) { return joins && rest.starts_with(letters); };
    if (joined("ffi")) {
      glyphs.push_back({kPlainFfi, at, at + 3});
    } else if (joined("fi")) {
      glyphs.push_back({kPlainFi, at, at + 2});
    } else if (joined("ff")) {
      glyphs.push_back({kPlainFf, at, at + 2});
    } else if (joined("fl")) {
      glyphs.push_back({kPlainFl, at, at + 2});
    } else {
      glyphs.push_back({static_cast<std::uint32_t>(rest[0]), at, at + 1});
    }
    at = glyphs.back().end;
  }
  return glyphs;
}

// The width of `glyphs` in pixels, with or without a hyphen after them: each
// glyph's advance plus its kerning with what follows it, rounded to the nearest
// pixel, plus the letter spacing, and never negative.
std::uint32_t PlainWidth(const std::vector<PlainGlyph>& glyphs, bool hyphen, int spacing = 0) {
  const auto step = [spacing](int quarters) {
    return static_cast<std::uint32_t>(std::max(((std::max(quarters, 0) + 2) / 4) + spacing, 0));
  };
  std::uint32_t pixels = 0;
  for (std::size_t i = 0; i < glyphs.size(); ++i) {
    int quarters = static_cast<int>(PlainAdvance(glyphs[i].glyph));
    if (i + 1 < glyphs.size()) {
      quarters += PlainKerning(glyphs[i].glyph, glyphs[i + 1].glyph);
    } else if (hyphen) {
      quarters += PlainKerning(glyphs[i].glyph, kPlainHyphen);
    }
    pixels += step(quarters);
  }
  return pixels + (hyphen ? step(static_cast<int>(PlainAdvance(kPlainHyphen))) : 0U);
}

TEST_F(FaceMeasureTest, CountsEveryLineAWordCanBeBrokenIntoAsItIsDrawn) {
  // Words made of the letters that the serif joins and kerns and a few that it
  // does not, cut at random places, with no letter spacing, with some, and
  // with less than none, which join nothing. The test checks each line against
  // the simple layout of the text that the line would have.
  // NOLINTNEXTLINE(bugprone-random-generator-seed): the same words every run, so that a failure can be found again.
  std::mt19937 random(20261127);
  const std::string_view letters = "fffiilkzoc";
  int middles = 0;
  int insideLigatures = 0;
  int lineEnds = 0;
  for (int round = 0; round < 9000; ++round) {
    const int spacing = round % 3 == 0 ? 0 : (round % 3 == 1 ? 3 : -11);
    const bool joins = spacing == 0;
    measure_.SetLetterSpacing(0, static_cast<std::int16_t>(spacing));
    const std::size_t length = 2 + (random() % 8);
    std::string word;
    for (std::size_t i = 0; i < length; ++i) {
      const std::size_t which = random() % letters.size();
      word += letters[which];
    }
    std::vector<std::size_t> cuts;
    for (std::size_t at = 1; at < length; ++at) {
      const bool cut = random() % 2 == 0;
      if (cut) {
        cuts.push_back(at);
      }
    }
    const Measured measured = Pieces(word, cuts);
    // Where each piece begins and ends.
    std::vector<std::size_t> edges = {0};
    edges.insert(edges.end(), cuts.begin(), cuts.end());
    edges.push_back(length);
    const std::size_t pieces = edges.size() - 1;
    const std::vector<PlainGlyph> whole = PlainGlyphs(word, 0, length, joins);
    for (const PlainGlyph& glyph : whole) {
      for (const std::size_t cut : cuts) {
        insideLigatures += cut > glyph.begin && cut < glyph.end ? 1 : 0;
      }
    }
    for (std::size_t first = 0; first < pieces; ++first) {
      std::uint32_t sum = 0;
      for (std::size_t last = first; last < pieces; ++last) {
        sum += measured.widths[last];
        const std::vector<PlainGlyph> line = PlainGlyphs(word, edges[first], edges[last + 1], joins);
        const std::string what =
            word + " from " + std::to_string(edges[first]) + " to " + std::to_string(edges[last + 1]);
        if (last + 1 == pieces) {
          // From any cut to the end of the word: the sum of the pieces alone.
          EXPECT_EQ(sum, PlainWidth(line, false, spacing)) << what;
        }
        if (first == 0) {
          // From the start of the word to any cut, with a hyphen, and with
          // nothing shown, where that is no narrower than the pieces.
          EXPECT_EQ(sum + measured.hyphens[last], std::max(sum, PlainWidth(line, true, spacing))) << what;
          EXPECT_EQ(sum + measured.lineEnds[last], std::max(sum, PlainWidth(line, false, spacing))) << what;
          lineEnds += measured.lineEnds[last] != 0 ? 1 : 0;
          continue;
        }
        // A line from the middle of the word: exact where it has a glyph that
        // is the same in the whole word, in the text from its first cut onward,
        // and in the text up to its second cut.
        const std::vector<PlainGlyph> fromFirst = PlainGlyphs(word, edges[first], length, joins);
        const std::vector<PlainGlyph> toLast = PlainGlyphs(word, 0, edges[last + 1], joins);
        bool unchanged = false;
        for (const PlainGlyph& glyph : whole) {
          unchanged = unchanged || (glyph.begin >= edges[first] && glyph.end <= edges[last + 1] &&
                                    std::ranges::find(fromFirst, glyph) != fromFirst.end() &&
                                    std::ranges::find(toLast, glyph) != toLast.end());
        }
        if (unchanged) {
          ++middles;
          EXPECT_EQ(sum + measured.hyphens[last], std::max(sum, PlainWidth(line, true, spacing))) << what;
          EXPECT_EQ(sum + measured.lineEnds[last], std::max(sum, PlainWidth(line, false, spacing))) << what;
        }
      }
    }
  }
  // The words had cuts inside their ligatures, middles that the test checked,
  // and cuts where a line that ends with nothing shown is wider than its
  // pieces.
  EXPECT_GT(insideLigatures, 1000);
  EXPECT_GT(middles, 1000);
  EXPECT_GT(lineEnds, 100);
}

// The lines of a paragraph set with it, each word's place and width.
class Lines final : public bn::layout::TextLineSink {
 public:
  void OnLine(const bn::layout::TextLine& line) noexcept override { lines.push_back(line); }
  std::vector<bn::layout::TextLine> lines;
};

TEST_F(FaceMeasureTest, SetsAParagraphWhoseLinesAreAsWideAsTheirGlyphs) {
  std::array<bn::layout::LineBreaker::Node, 64> nodes{};
  std::array<bn::layout::ParagraphSetter::Record, 256> records{};
  Lines sink;
  bn::layout::ParagraphSetter setter(nodes, records);
  const std::string_view text = "abc def ghi jkl mno pqr stu vwx";
  // Room in quarters of a pixel for three words and their spaces, but not four.
  const auto width = static_cast<std::uint16_t>(Width("abc") + 20 + Width("def") + 20 + Width("ghi") + 30);
  ASSERT_EQ(
      setter.Begin({.widths = {.first = {}, .rest = width}, .hyphenPenalty = 0, .hyphenCosts = {}}, measure_, sink),
      bn::layout::ParagraphStatus::kOk);
  std::size_t given = 0;
  for (int calls = 0; given < text.size() && calls < 1000; ++calls) {
    given += setter.AddText(text.substr(given), 0);
  }
  ASSERT_EQ(given, text.size());
  bool finished = false;
  for (int calls = 0; !finished && calls < 1000; ++calls) {
    finished = setter.Finish();
  }
  ASSERT_TRUE(finished);
  // The letters grow wider through the alphabet: three words on the first line,
  // then two, two and one.
  ASSERT_EQ(sink.lines.size(), 4U);
  for (const bn::layout::TextLine& line : sink.lines) {
    // A line's natural width is its words' glyphs and the spaces between them,
    // each a whole number of pixels: its advance plus half a pixel, rounded
    // down to a whole pixel.
    const std::string_view words = text.substr(line.begin, line.end - line.begin);
    std::uint32_t wanted = 0;
    for (const char c : words) {
      const std::uint32_t advance = c == ' ' ? 20U : 40U + static_cast<std::uint32_t>(c - 'a');
      wanted += ((advance + 2U) / 4U) * 4U;
    }
    EXPECT_EQ(line.width, wanted) << words;
    EXPECT_EQ(line.width % 4U, 0U) << words;
    EXPECT_LE(line.width, width) << words;
  }
}

TEST_F(FaceMeasureTest, SetsAParagraphOfJoinedLettersInLinesAsWideAsTheyAreDrawn) {
  // Words that the hyphenator breaks between two f's, and words with a
  // hyphen-minus in them, after which a line may end with nothing shown, laid
  // out at many widths, none too narrow for the longest word. Every line is as
  // wide as its text laid out the simple way by itself, with its hyphen if it
  // has one: a line that ends after a hyphen-minus has the hyphen-minus's own
  // step, and not the step that brings the next line's k closer.
  bn::layout::Hyphenator hyphenator;
  ASSERT_EQ(hyphenator.Open(bn::hyphenation::BuiltIn().front().table), bn::layout::HyphenStatus::kOk);
  std::string text;
  for (int times = 0; times < 6; ++times) {
    text +=
        "the official offered coffee in the difficult office and a waffle to the staff of an affluent "
        "sheriff whose efficient kazoo baffled a zinc fiddle and a half-known fife-keeper with self-kindled "
        "ink-kegs ";
  }
  text.pop_back();
  std::array<bn::layout::LineBreaker::Node, 256> nodes{};
  std::array<bn::layout::ParagraphSetter::Record, 768> records{};
  int hyphened = 0;
  int brokenInALigature = 0;
  int afterAHyphenMinus = 0;
  for (std::uint16_t pixels = 130; pixels < 330; pixels += 7) {
    Lines sink;
    bn::layout::ParagraphSetter setter(nodes, records);
    setter.UseHyphenator(&hyphenator);
    const auto width = static_cast<std::uint16_t>(pixels * 4);
    ASSERT_EQ(
        setter.Begin({.widths = {.first = {}, .rest = width}, .hyphenPenalty = 0, .hyphenCosts = {}}, measure_, sink),
        bn::layout::ParagraphStatus::kOk);
    std::size_t given = 0;
    for (int calls = 0; given < text.size() && calls < 100000; ++calls) {
      given += setter.AddText(std::string_view(text).substr(given), 0);
    }
    ASSERT_EQ(given, text.size());
    bool finished = false;
    for (int calls = 0; !finished && calls < 100000; ++calls) {
      finished = setter.Finish();
    }
    ASSERT_TRUE(finished);
    EXPECT_EQ(setter.LastResortCuts(), 0U) << pixels;
    for (const bn::layout::TextLine& line : sink.lines) {
      std::uint32_t wanted = 0;
      std::size_t at = line.begin;
      while (at < line.end) {
        if (text[at] == ' ') {
          wanted += 5;
          ++at;
          continue;
        }
        std::size_t end = at;
        while (end < line.end && text[end] != ' ') {
          ++end;
        }
        wanted += PlainWidth(PlainGlyphs(text, at, end), line.hyphen && end == line.end);
        at = end;
      }
      EXPECT_EQ(line.width, wanted * 4U) << pixels << ": " << text.substr(line.begin, line.end - line.begin);
      EXPECT_LE(line.width, width) << pixels;
      hyphened += line.hyphen ? 1 : 0;
      // A line that ends between two f's, or between an f and an i that
      // the whole word draws as one glyph.
      if (line.hyphen && text[line.end - 1] == 'f' && (text[line.end] == 'f' || text[line.end] == 'i')) {
        ++brokenInALigature;
      }
      afterAHyphenMinus += !line.hyphen && text[line.end - 1] == '-' ? 1 : 0;
    }
  }
  EXPECT_GT(hyphened, 100);
  EXPECT_GT(brokenInALigature, 20);
  EXPECT_GT(afterAHyphenMinus, 20);
}

// ---- A fallback face for each style ----

// A face at two sizes with only an a and a hyphen, and a fallback face at each
// size with a Greek alpha and a beta: 11 and 12 pixels at the smaller size, 16
// and 18 at the larger. Each fallback kerns a beta closer to an alpha before
// it, by 2 pixels and by 4. The larger fallback draws an alpha after a beta as
// one glyph of 25 pixels, and the smaller does not. The face draws a missing
// character 9 pixels wide at the smaller size and 13 at the larger.
std::vector<std::uint8_t> TwoSizes() {
  ImageFace small = bn::test::EmptyFace(0, 0, 20);
  small.glyphs['a'] = Block(40, 8, 10);
  small.glyphs['-'] = Block(20, 5, 2);
  small.missing = Block(36, 8, 12, 1);
  ImageFace large = bn::test::EmptyFace(0, 0, 30);
  large.glyphs['a'] = Block(60, 12, 15);
  large.glyphs['-'] = Block(32, 5, 2);
  large.missing = Block(52, 8, 12, 1);
  ImageFace smallFallback = bn::test::EmptyFace(3, 0, 20);
  smallFallback.glyphs[0x3B1] = Block(44, 8, 10);
  smallFallback.glyphs[0x3B2] = Block(48, 8, 10);
  smallFallback.kerning[{0x3B1, 0x3B2}] = -8;
  ImageFace largeFallback = bn::test::EmptyFace(3, 0, 30);
  largeFallback.glyphs[0x3B1] = Block(64, 12, 15);
  largeFallback.glyphs[0x3B2] = Block(72, 12, 15);
  largeFallback.kerning[{0x3B1, 0x3B2}] = -16;
  largeFallback.extras = {Block(100, 20, 15)};
  largeFallback.ligatures = {{.letters = {0x3B2, 0x3B1}, .extra = 0}};
  return FontImageBytes({small, large, smallFallback, largeFallback});
}

constexpr std::string_view kAlpha = "\xCE\xB1";
constexpr std::string_view kAlphaBeta = "\xCE\xB1\xCE\xB2";
constexpr std::string_view kBetaAlpha = "\xCE\xB2\xCE\xB1";

TEST(FaceMeasure, DrawsWhatAStyleLacksFromTheStylesOwnFallbackFace) {
  const std::vector<std::uint8_t> image = TwoSizes();
  FontImage fonts;
  ASSERT_EQ(fonts.Open(image), FontStatus::kOk);
  FaceMeasure measure;
  measure.SetFace(0, fonts.Find(FaceRole::kSerif, 0, 20));
  measure.SetFace(1, fonts.Find(FaceRole::kSerif, 0, 30));
  measure.SetFace(2, fonts.Find(FaceRole::kSerif, 0, 20));
  measure.SetFallback(0, fonts.Find(FaceRole::kFallback, 0, 20));
  measure.SetFallback(1, fonts.Find(FaceRole::kFallback, 0, 30));
  EXPECT_EQ(measure.FallbackOf(0).Size(), 20);
  EXPECT_EQ(measure.FallbackOf(1).Size(), 30);
  EXPECT_FALSE(measure.FallbackOf(2).Valid());

  // Each style draws a letter from its own fallback. A style without a fallback
  // draws the face's glyph for a missing character.
  EXPECT_EQ(WidthIn(measure, kAlpha, 0), 11U);
  EXPECT_EQ(WidthIn(measure, kAlpha, 1), 16U);
  EXPECT_EQ(WidthIn(measure, kAlpha, 2), 9U);
  // Each pair is kerned as the style's own fallback kerns it: 9 and 12 pixels,
  // and 12 and 18.
  EXPECT_EQ(WidthIn(measure, kAlphaBeta, 0), 21U);
  EXPECT_EQ(WidthIn(measure, kAlphaBeta, 1), 30U);
  EXPECT_EQ(WidthIn(measure, kAlphaBeta, 2), 18U);
  // Letters are joined where the style's own fallback joins them, and not where
  // another style's fallback would.
  EXPECT_EQ(WidthIn(measure, kBetaAlpha, 0), 23U);
  EXPECT_EQ(WidthIn(measure, kBetaAlpha, 1), 25U);
  EXPECT_EQ(WidthIn(measure, kBetaAlpha, 2), 18U);
  EXPECT_EQ(measure.JoinMarks(0), 0U);
  EXPECT_NE(measure.JoinMarks(1), 0U);

  // A style with no face has style 0's, and style 0's fallback with it.
  EXPECT_EQ(measure.FallbackOf(5).Size(), 20);
  EXPECT_EQ(measure.FallbackOf(0xFFFF).Size(), 20);
  EXPECT_EQ(WidthIn(measure, kAlphaBeta, 5), 21U);
  // A fallback set for a style past the last one goes to no style.
  measure.SetFallback(FaceMeasure::kMostStyles, fonts.Find(FaceRole::kFallback, 0, 30));
  EXPECT_EQ(WidthIn(measure, kAlphaBeta, 0), 21U);

  // One fallback for every style.
  measure.SetFallback(fonts.Find(FaceRole::kFallback, 0, 30));
  for (const std::uint16_t style : {std::uint16_t{0}, std::uint16_t{1}, std::uint16_t{2}, std::uint16_t{5}}) {
    EXPECT_EQ(WidthIn(measure, kAlphaBeta, style), 30U) << style;
    EXPECT_EQ(WidthIn(measure, kBetaAlpha, style), 25U) << style;
  }
  measure.SetFallback({});
  EXPECT_EQ(WidthIn(measure, kAlpha, 0), 9U);
  EXPECT_EQ(WidthIn(measure, kAlpha, 1), 13U);
}

TEST(FaceMeasure, FindsWhatAStyleJoinsAgainWhenItsFallbackOrItsFaceIsSetAndLeavesTheOthers) {
  const std::vector<std::uint8_t> image = TwoSizes();
  FontImage fonts;
  ASSERT_EQ(fonts.Open(image), FontStatus::kOk);
  FaceMeasure measure;
  measure.SetFace(0, fonts.Find(FaceRole::kSerif, 0, 20));
  measure.SetFace(1, fonts.Find(FaceRole::kSerif, 0, 20));
  measure.SetFallback(0, fonts.Find(FaceRole::kFallback, 0, 20));
  measure.SetFallback(1, fonts.Find(FaceRole::kFallback, 0, 30));
  // The measure finds what each style joins, and its hyphen, once it measures
  // text in that style.
  EXPECT_EQ(WidthIn(measure, kBetaAlpha, 0), 23U);
  EXPECT_EQ(WidthIn(measure, kBetaAlpha, 1), 25U);
  Glyph hyphen;
  ASSERT_TRUE(measure.HyphenGlyph(1, hyphen));
  EXPECT_EQ(hyphen.advance, 20);

  // With another fallback for the first style, that style joins as the new
  // fallback does, and the second style is unchanged.
  measure.SetFallback(0, fonts.Find(FaceRole::kFallback, 0, 30));
  EXPECT_EQ(WidthIn(measure, kBetaAlpha, 0), 25U);
  EXPECT_EQ(WidthIn(measure, kBetaAlpha, 1), 25U);
  measure.SetFallback(0, fonts.Find(FaceRole::kFallback, 0, 20));
  EXPECT_EQ(WidthIn(measure, kBetaAlpha, 0), 23U);
  EXPECT_EQ(WidthIn(measure, kBetaAlpha, 1), 25U);

  // With another face for the second style, the style's hyphen is that face's,
  // in the hyphen width of a line that ends with one.
  const auto hyphened = [&measure](std::uint16_t style) {
    const std::array<std::uint8_t, 1> ends{1};
    std::array<std::uint16_t, 1> widths{};
    std::array<std::uint16_t, 1> hyphens{};
    measure.Measure("a", style, ends, widths, hyphens);
    return hyphens[0] / FaceMeasure::kUnitsToAPixel;
  };
  EXPECT_EQ(hyphened(1), 5);
  EXPECT_EQ(hyphened(0), 5);
  measure.SetFace(1, fonts.Find(FaceRole::kSerif, 0, 30));
  EXPECT_EQ(hyphened(1), 8);
  EXPECT_EQ(hyphened(0), 5);
  // A style with no face of its own is measured as style 0, whose hyphen
  // changes with style 0's face.
  EXPECT_EQ(hyphened(4), 5);
  measure.SetFace(0, fonts.Find(FaceRole::kSerif, 0, 30));
  EXPECT_EQ(hyphened(4), 8);
  EXPECT_EQ(hyphened(0), 8);
}

}  // namespace
