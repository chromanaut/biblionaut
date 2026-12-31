#include "layout/line_placer.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <map>
#include <ostream>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "draw/font.h"
#include "font_image.h"
#include "hyphenation/built_in.h"
#include "layout/face_measure.h"
#include "layout/hyphenator.h"
#include "layout/line_breaker.h"
#include "layout/paragraph_setter.h"

namespace {

using bn::draw::FaceRole;
using bn::draw::FontImage;
using bn::draw::FontStatus;
using bn::draw::Glyph;
using bn::layout::FaceMeasure;
using bn::layout::LinePlacer;
using bn::test::Block;
using bn::test::ImageFace;
using bn::test::ImageGlyph;

// A serif face whose letters each move the pen 10 pixels, except a, which moves
// it 10 and a half. Its space is 5 pixels and its hyphen 6. A u after a q is 2
// pixels nearer, a hyphen after an o 1 pixel nearer, and a q after a hyphen 2
// and a half pixels nearer, which rounds to 2. An f and an i form a
// ligature of 15 pixels, a glyph that no character maps to. An italic of the
// serif, whose letters move the pen 12 and whose space is 6, has no kerning and
// no ligatures. And a fallback face with a Greek alpha of 9.
std::vector<std::uint8_t> Faces() {
  ImageFace serif = bn::test::EmptyFace(0, 0);
  ImageFace italic = bn::test::EmptyFace(0, bn::draw::kItalic);
  for (std::uint32_t letter = 'a'; letter <= 'z'; ++letter) {
    serif.glyphs[letter] = Block(40, 8, 10);
    italic.glyphs[letter] = Block(48, 9, 10);
  }
  serif.glyphs['a'].advance = 42;
  serif.glyphs[' '] = bn::test::Blank(20);
  italic.glyphs[' '] = bn::test::Blank(24);
  serif.glyphs['-'] = Block(24, 5, 2);
  italic.glyphs['-'] = Block(24, 5, 2);
  serif.glyphs[0xE9] = Block(44, 8, 13);
  serif.kerning[{'q', 'u'}] = -8;
  serif.kerning[{'o', '-'}] = -4;
  serif.kerning[{'-', 'q'}] = -10;
  serif.extras = {Block(60, 14, 10)};
  serif.ligatures = {{.letters = {'f', 'i'}, .extra = 0}};
  ImageFace fallback = bn::test::EmptyFace(3, 0);
  fallback.glyphs[0x3B1] = Block(36, 8, 10);
  return bn::test::FontImageBytes({serif, italic, fallback});
}

constexpr std::uint16_t kSerif = 0;
constexpr std::uint16_t kItalic = 1;

// A glyph that the placer reports: its bitmap, its advance, its pen position,
// and its distance above the baseline.
struct Told {
  int width = 0;
  int height = 0;
  int left = 0;
  int top = 0;
  int advance = 0;
  int pen = 0;
  int rise = 0;
};

class Teller final : public bn::layout::GlyphSink {
 public:
  void OnGlyph(const Glyph& glyph, std::int32_t pen, std::int32_t rise) noexcept override {
    told.push_back({.width = glyph.width,
                    .height = glyph.height,
                    .left = glyph.left,
                    .top = glyph.top,
                    .advance = glyph.advance,
                    .pen = pen,
                    .rise = rise});
  }
  void OnStep(const Step& step) noexcept override { steps.push_back(step); }
  void OnPicture(std::int32_t pen, std::uint16_t width) noexcept override { pictures.emplace_back(pen, width); }
  // Returns each step as "from-to", followed by "s" for a space and by ":" and
  // the marks if it has any, so that a test can compare a whole line of them at
  // once.
  std::string Steps() const {
    std::string said;
    for (const Step& step : steps) {
      said += (said.empty() ? "" : " ") + std::to_string(step.from) + "-" + std::to_string(step.to) +
              (step.space ? "s" : "") + (step.marks != 0 ? ":" + std::to_string(step.marks) : "");
    }
    return said;
  }
  std::vector<int> Rises() const {
    std::vector<int> rises;
    rises.reserve(told.size());
    for (const Told& one : told) {
      rises.push_back(one.rise);
    }
    return rises;
  }
  std::vector<int> Pens() const {
    std::vector<int> pens;
    pens.reserve(told.size());
    for (const Told& one : told) {
      pens.push_back(one.pen);
    }
    return pens;
  }
  std::vector<Told> told;
  std::vector<Step> steps;
  // Each inline picture: its pen position and its width.
  std::vector<std::pair<int, int>> pictures;
};

class LinePlacerTest : public testing::Test {
 protected:
  void SetUp() override {
    ASSERT_EQ(fonts_.Open(image_), FontStatus::kOk);
    measure_.SetFace(kSerif, fonts_.Find(FaceRole::kSerif, 0, 20));
    measure_.SetFace(kItalic, fonts_.Find(FaceRole::kSerif, bn::draw::kItalic, 20));
    measure_.SetFallback(fonts_.Find(FaceRole::kFallback, 0, 20));
  }

  // Places a line of `text` in the serif, starting at `pen`, and returns where
  // the pen ends.
  int Place(std::string_view text, bool hyphen = false, std::int32_t pen = 0, std::uint32_t spread = 0,
            std::uint16_t spaces = 0) {
    teller_.told.clear();
    teller_.steps.clear();
    teller_.pictures.clear();
    placer_.Begin(teller_, pen, spread, spaces);
    placer_.Add(text, kSerif);
    return placer_.End(hyphen);
  }

  // Begins a line at pen 0 for a test that adds its text piece by piece.
  void Begin(std::uint32_t spread = 0, std::uint16_t spaces = 0) {
    teller_.told.clear();
    teller_.steps.clear();
    teller_.pictures.clear();
    placer_.Begin(teller_, 0, spread, spaces);
  }

  std::vector<std::uint8_t> image_ = Faces();
  FontImage fonts_;
  FaceMeasure measure_;
  LinePlacer placer_{measure_};
  Teller teller_;
};

TEST_F(LinePlacerTest, ReportsEachGlyphsPenPositionAndMovesThePenByTheGlyphsStep) {
  EXPECT_EQ(Place("bcd", false, 7), 37);
  EXPECT_EQ(teller_.Pens(), (std::vector<int>{7, 17, 27}));
  // An a moves the pen half a pixel more, which is a whole pixel on the page,
  // wherever the a appears.
  EXPECT_EQ(Place("abab"), 42);
  EXPECT_EQ(teller_.Pens(), (std::vector<int>{0, 11, 21, 32}));
  // A line of nothing.
  EXPECT_EQ(Place("", false, 5), 5);
  EXPECT_TRUE(teller_.told.empty());
}

TEST_F(LinePlacerTest, MovesThePenByEverySpaceOfARunAndTreatsTheRunAsOnePlaceBetweenWords) {
  EXPECT_EQ(Place("b c"), 25);
  EXPECT_EQ(teller_.Pens(), (std::vector<int>{0, 15}));
  // Two spaces, a tab and a carriage return are each as wide as a space.
  EXPECT_EQ(Place("b  c"), 30);
  EXPECT_EQ(Place("b\tc"), 25);
  EXPECT_EQ(Place("b \r\tc"), 35);
  // The spread goes to the place once, however many spaces the place has.
  EXPECT_EQ(Place("b   c", false, 0, 4, 1), 39);
  EXPECT_EQ(teller_.Pens(), (std::vector<int>{0, 29}));
  // A space has the width of a space in its own style.
  teller_.told.clear();
  placer_.Begin(teller_, 0, 0, 1);
  placer_.Add("b", kSerif);
  placer_.Add(" ", kItalic);
  placer_.Add("c", kSerif);
  EXPECT_EQ(placer_.End(false), 26);
}

TEST_F(LinePlacerTest, SharesALinesJustificationAmongItsPlacesAndSpreadsTheLeftoverPixelsEvenly) {
  // Four words and three places, 55 pixels wide before any spread.
  EXPECT_EQ(Place("b b b b", false, 0, 3, 3), 58);
  EXPECT_EQ(teller_.Pens(), (std::vector<int>{0, 16, 32, 48}));
  // One leftover pixel goes to the middle place.
  EXPECT_EQ(Place("b b b b", false, 0, 4, 3), 59);
  EXPECT_EQ(teller_.Pens(), (std::vector<int>{0, 16, 33, 49}));
  // Two go to the first and the last.
  EXPECT_EQ(Place("b b b b", false, 0, 5, 3), 60);
  EXPECT_EQ(teller_.Pens(), (std::vector<int>{0, 17, 33, 50}));
  // With no place to put it in, the placer spreads nothing.
  EXPECT_EQ(Place("bbbb", false, 0, 9, 0), 40);
  // A line ends where it should, whatever its spread and however many places it
  // has.
  for (std::uint16_t places = 1; places < 9; ++places) {
    std::string text = "b";
    for (std::uint16_t i = 0; i < places; ++i) {
      text += " b";
    }
    for (std::uint32_t spread = 0; spread < 40; ++spread) {
      EXPECT_EQ(Place(text, false, 0, spread, places), static_cast<int>(10 + (15 * places) + spread));
      // No place receives more than one pixel more than another.
      int least = 1000;
      int most = 0;
      for (std::size_t i = 1; i < teller_.told.size(); ++i) {
        least = std::min(least, teller_.told[i].pen - teller_.told[i - 1].pen);
        most = std::max(most, teller_.told[i].pen - teller_.told[i - 1].pen);
      }
      EXPECT_LE(most - least, 1) << places << " places, " << spread;
    }
  }
}

TEST_F(LinePlacerTest, KernsWithinAStretchButNotAcrossASpaceAStyleChangeOrACharacterThatIsNotDrawn) {
  EXPECT_EQ(Place("qu"), 18);
  EXPECT_EQ(teller_.Pens(), (std::vector<int>{0, 8}));
  EXPECT_EQ(Place("q u"), 25);
  EXPECT_EQ(teller_.Pens(), (std::vector<int>{0, 15}));
  // A soft hyphen is not drawn, and the placer reports nothing for it.
  EXPECT_EQ(Place("q\xC2\xADu"), 20);
  EXPECT_EQ(teller_.Pens(), (std::vector<int>{0, 10}));
  // The same letters in two styles.
  teller_.told.clear();
  placer_.Begin(teller_, 0, 0, 0);
  placer_.Add("q", kSerif);
  placer_.Add("u", kItalic);
  EXPECT_EQ(placer_.End(false), 22);
  EXPECT_EQ(teller_.Pens(), (std::vector<int>{0, 10}));
  ASSERT_EQ(teller_.told.size(), 2U);
  EXPECT_EQ(teller_.told[1].width, 9);
  // And in two styles that one face draws, as where a family has no italic.
  measure_.SetFace(kItalic, fonts_.Find(FaceRole::kSerif, 0, 20));
  teller_.told.clear();
  placer_.Begin(teller_, 0, 0, 0);
  placer_.Add("q", kSerif);
  placer_.Add("u", kItalic);
  EXPECT_EQ(placer_.End(false), 20);
  EXPECT_EQ(teller_.Pens(), (std::vector<int>{0, 10}));
}

TEST_F(LinePlacerTest, JoinsAndKernsTheLettersOfAStretchThatArrivesInSeveralPieces) {
  teller_.told.clear();
  placer_.Begin(teller_, 0, 0, 0);
  placer_.Add("bf", kSerif);
  placer_.Add("i", kSerif);
  placer_.Add("", kSerif);
  placer_.Add("q", kSerif);
  placer_.Add("u", kSerif);
  EXPECT_EQ(placer_.End(false), 43);
  // A b, the glyph for the f and the i, a q, and a u two pixels nearer.
  EXPECT_EQ(teller_.Pens(), (std::vector<int>{0, 10, 25, 33}));
  ASSERT_EQ(teller_.told.size(), 4U);
  EXPECT_EQ(teller_.told[1].width, 14);

  // A character whose bytes arrive in two pieces is one character, in the style
  // of its first byte.
  teller_.told.clear();
  placer_.Begin(teller_, 0, 0, 0);
  placer_.Add("b\xC3", kSerif);
  placer_.Add(
      "\xA9"
      "b",
      kItalic);
  EXPECT_EQ(placer_.End(false), 33);
  ASSERT_EQ(teller_.told.size(), 3U);
  EXPECT_EQ(teller_.told[1].advance, 44);
  EXPECT_EQ(teller_.told[2].width, 9);
}

TEST_F(LinePlacerTest, PlacesAHyphenKernedWithTheLastGlyphOfALineThatEndsInsideAWord) {
  EXPECT_EQ(Place("bb", true), 26);
  EXPECT_EQ(teller_.Pens(), (std::vector<int>{0, 10, 20}));
  ASSERT_EQ(teller_.told.size(), 3U);
  EXPECT_EQ(teller_.told[2].width, 5);
  // After an o the hyphen is a pixel nearer.
  EXPECT_EQ(Place("bo", true), 25);
  EXPECT_EQ(teller_.Pens(), (std::vector<int>{0, 10, 19}));
  // And no hyphen where the line ends without one.
  EXPECT_EQ(Place("bo", false), 20);
  EXPECT_EQ(teller_.told.size(), 2U);
}

TEST_F(LinePlacerTest, ReportsEachGlyphAtItsStylesRiseAndAdvancesThePenAsForAnyOther) {
  const auto line = [this] {
    teller_.told.clear();
    placer_.Begin(teller_, 0, 0, 0);
    placer_.Add("q", kSerif);
    placer_.Add("u", kItalic);
    placer_.Add(" q", kSerif);
    return placer_.End(false);
  };
  const int plainEnd = line();
  const std::vector<int> plainPens = teller_.Pens();
  EXPECT_EQ(teller_.Rises(), (std::vector<int>{0, 0, 0}));
  measure_.SetRise(kItalic, 7);
  EXPECT_EQ(line(), plainEnd);
  EXPECT_EQ(teller_.Pens(), plainPens);
  EXPECT_EQ(teller_.Rises(), (std::vector<int>{0, 7, 0}));
  // Below the baseline, with the hyphen at the line's end standing where the
  // text before it stands.
  measure_.SetRise(kItalic, -5);
  teller_.told.clear();
  placer_.Begin(teller_, 0, 0, 0);
  placer_.Add("q", kSerif);
  placer_.Add("bb", kItalic);
  placer_.End(true);
  EXPECT_EQ(teller_.Rises(), (std::vector<int>{0, -5, -5, -5}));
}

TEST_F(LinePlacerTest, MovesThePenByTheLetterSpacingAfterEachCharacterSpaceAndHyphen) {
  measure_.SetLetterSpacing(kSerif, 2);
  // Letters of 10 pixels and a space of 5.
  EXPECT_EQ(Place("bc d"), 12 + 12 + 7 + 12);
  EXPECT_EQ(teller_.Pens(), (std::vector<int>{0, 12, 31}));
  // The letters of "fi" are not joined. The o is a pixel closer to a hyphen of
  // 6 pixels, which the spacing follows too.
  EXPECT_EQ(Place("fio", true), 12 + 12 + 11 + 8);
  EXPECT_EQ(teller_.Pens(), (std::vector<int>{0, 12, 24, 35}));
  // The text of another style has its own.
  placer_.Begin(teller_, 0, 0, 0);
  placer_.Add("b", kSerif);
  placer_.Add("b", kItalic);
  EXPECT_EQ(placer_.End(false), 12 + 12);
  measure_.SetLetterSpacing(kSerif, -3);
  EXPECT_EQ(Place("bc d"), 7 + 7 + 2 + 7);
  EXPECT_EQ(teller_.Pens(), (std::vector<int>{0, 7, 16}));
}

TEST_F(LinePlacerTest, DrawsACharacterTheFaceLacksFromTheFallbackOrAsTheFacesGlyphZero) {
  EXPECT_EQ(Place("b\xCE\xB1"
                  "b"),
            29);
  EXPECT_EQ(teller_.Pens(), (std::vector<int>{0, 10, 19}));
  // The mark moves the pen 10.
  EXPECT_EQ(Place("b\xCE\xB2"
                  "b"),
            30);
  EXPECT_EQ(teller_.told.size(), 3U);
}

TEST_F(LinePlacerTest, DrawsATooLongStretchInPartsAndKernsNothingFromOnePartToTheNext) {
  const std::size_t most = LinePlacer::kMostStretchBytes;
  // The q is the last byte of the first part, and the u the first of the
  // second.
  std::string text(most - 1, 'b');
  text += "qub";
  EXPECT_EQ(Place(text), static_cast<int>((most + 2) * 10));
  EXPECT_EQ(teller_.told.size(), most + 2);
  // In the middle of a part, the placer kerns them as usual.
  text = std::string(most - 2, 'b') + "qub";
  EXPECT_EQ(Place(text), static_cast<int>(((most + 1) * 10) - 2));
  // A character in progress where a part would end is finished first.
  text = std::string(most - 1, 'b') +
         "\xC3\xA9"
         "b";
  EXPECT_EQ(Place(text), static_cast<int>((most * 10) + 11));
  ASSERT_EQ(teller_.told.size(), most + 1);
  EXPECT_EQ(teller_.told[most - 1].advance, 44);
  // Many times as long.
  text = std::string(most * 5, 'b');
  EXPECT_EQ(Place(text), static_cast<int>(most * 50));
}

TEST_F(LinePlacerTest, ReportsEveryMovementOfThePenFromTheLinesStartToItsEnd) {
  // Glyphs, a space, a glyph kerned with the one after it, and the hyphen,
  // kerned with the o before it.
  EXPECT_EQ(Place("bc quo", true, 7), 65);
  EXPECT_EQ(teller_.Steps(), "7-17 17-27 27-32s 32-40 40-50 50-59 59-65");
  // A line's spread goes with the space of its place. Each space of a run is a
  // movement of its own, and a character that is not drawn moves nothing.
  EXPECT_EQ(Place("b \t c\xC2\xAD"
                  "d",
                  false, 0, 4, 1),
            49);
  EXPECT_EQ(teller_.Steps(), "0-10 10-19s 19-24s 24-29s 29-39 39-49");
  // Each step follows on from the one before, and the last ends at the end.
  for (std::size_t i = 1; i < teller_.steps.size(); ++i) {
    EXPECT_EQ(teller_.steps[i].from, teller_.steps[i - 1].to) << i;
  }
}

TEST_F(LinePlacerTest, ReportsEachMovementWithTheStyleRiseAndMarksOfItsText) {
  measure_.SetRise(kItalic, 5);
  teller_.steps.clear();
  placer_.Begin(teller_, 0, 0, 1);
  placer_.Add("b", kSerif, 1);
  placer_.Add("c ", kSerif, 2);
  placer_.Add("d", kItalic, 3);
  // Only two marks are kept.
  placer_.Add("e", kItalic, 0xFC);
  EXPECT_EQ(placer_.End(true), 55);
  EXPECT_EQ(teller_.Steps(), "0-10:1 10-20:2 20-25s:2 25-37:3 37-49 49-55");
  ASSERT_EQ(teller_.steps.size(), 6U);
  const std::vector<int> marks = {1, 2, 2, 3, 0, 0};
  const std::vector<int> styles = {kSerif, kSerif, kSerif, kItalic, kItalic, kItalic};
  const std::vector<int> rises = {0, 0, 0, 5, 5, 5};
  for (std::size_t i = 0; i < teller_.steps.size(); ++i) {
    EXPECT_EQ(teller_.steps[i].marks, marks[i]) << i;
    EXPECT_EQ(teller_.steps[i].style, styles[i]) << i;
    EXPECT_EQ(teller_.steps[i].rise, rises[i]) << i;
  }
}

TEST_F(LinePlacerTest, ReportsAGlyphWithTheMarksOfTheFirstByteItStandsFor) {
  // The ligature of an f and an i with the f marked and the i not, then the
  // other way around, and then a character whose bytes have different marks.
  teller_.steps.clear();
  placer_.Begin(teller_, 0, 0, 2);
  placer_.Add("f", kSerif, 1);
  placer_.Add("i ", kSerif, 0);
  placer_.Add("f", kSerif, 0);
  placer_.Add("i ", kSerif, 2);
  placer_.Add("\xC3", kSerif, 2);
  placer_.Add("\xA9", kSerif, 1);
  EXPECT_EQ(placer_.End(false), 51);
  EXPECT_EQ(teller_.Steps(), "0-15:1 15-20s 20-35 35-40s:2 40-51:2");
  ASSERT_EQ(teller_.steps.size(), 5U);
  EXPECT_EQ(teller_.steps[0].marks, 1);
  EXPECT_EQ(teller_.steps[2].marks, 0);
  EXPECT_EQ(teller_.steps[4].marks, 2);

  // A hyphen has the marks of the last byte of text before it: of the i in the
  // ligature of an f and an i, and of a character that is not drawn.
  teller_.steps.clear();
  placer_.Begin(teller_, 0, 0, 0);
  placer_.Add("f", kSerif, 1);
  placer_.Add("i", kSerif, 2);
  EXPECT_EQ(placer_.End(true), 21);
  EXPECT_EQ(teller_.Steps(), "0-15:1 15-21:2");
  teller_.steps.clear();
  placer_.Begin(teller_, 0, 0, 0);
  placer_.Add("\xC2\xAD", kSerif, 3);
  EXPECT_EQ(placer_.End(true), 6);
  EXPECT_EQ(teller_.Steps(), "0-6:3");
}

// A style that stands for an inline picture, `pixels` wide.
std::uint16_t Picture(int pixels) { return bn::layout::PictureStyle(static_cast<std::uint16_t>(4 * pixels)); }

TEST_F(LinePlacerTest, ReportsAnInlinePictureWhereItsLeftEdgeGoesAndMovesThePenPastIt) {
  Begin();
  placer_.Add("bc", kSerif);
  placer_.Add("\x1A", Picture(23));
  placer_.Add("de", kSerif);
  EXPECT_EQ(placer_.End(false), 63);
  EXPECT_EQ(teller_.pictures, (std::vector<std::pair<int, int>>{{20, 23}}));
  EXPECT_EQ(teller_.Pens(), (std::vector<int>{0, 10, 43, 53}));
  EXPECT_EQ(teller_.Steps(), "0-10 10-20 20-43 43-53 53-63");
  // As wide as the measure counts the line's pieces.
  std::array<std::uint16_t, 1> widths{};
  std::array<std::uint16_t, 1> hyphens{};
  measure_.Measure("\x1A", Picture(23), std::array<std::uint8_t, 1>{1}, widths, hyphens);
  EXPECT_EQ(widths[0], 4 * 23);

  // Nothing is kerned with a picture: the q before it moves the pen by its own
  // step, though a u after a q is 2 pixels nearer.
  Begin();
  placer_.Add("q", kSerif);
  placer_.Add("\x1A", Picture(5));
  placer_.Add("u", kSerif);
  EXPECT_EQ(placer_.End(false), 25);
  EXPECT_EQ(teller_.pictures, (std::vector<std::pair<int, int>>{{10, 5}}));
  EXPECT_EQ(teller_.Pens(), (std::vector<int>{0, 15}));

  // Two pictures of one width side by side, in one piece of text.
  Begin();
  placer_.Add("\x1A\x1A", Picture(7));
  EXPECT_EQ(placer_.End(false), 14);
  EXPECT_EQ(teller_.pictures, (std::vector<std::pair<int, int>>{{0, 7}, {7, 7}}));
}

TEST_F(LinePlacerTest, MovesAPictureWithTheJustificationOfTheSpacesBeforeIt) {
  // Two places between words, which share 4 pixels.
  Begin(4, 2);
  placer_.Add("bc ", kSerif);
  placer_.Add("\x1A", Picture(23));
  placer_.Add(" de", kSerif);
  EXPECT_EQ(placer_.End(false), 77);
  EXPECT_EQ(teller_.pictures, (std::vector<std::pair<int, int>>{{27, 23}}));
  EXPECT_EQ(teller_.Steps(), "0-10 10-20 20-27s 27-50 50-57s 57-67 67-77");
}

TEST_F(LinePlacerTest, GivesNoWidthToAByteThatContinuesAPictureAndShowsNoHyphenAfterOne) {
  // A byte that continues a character straight after a picture belongs to the
  // picture, as in the setter, whatever its style.
  Begin();
  placer_.Add("\x1A", Picture(9));
  placer_.Add("\x80\x80", kSerif);
  placer_.Add("b", kSerif);
  EXPECT_EQ(placer_.End(false), 19);
  EXPECT_EQ(teller_.Pens(), (std::vector<int>{9}));
  // One that begins nothing, in a picture's style, has no width either; one
  // that finishes a character goes with that character, in any style.
  Begin();
  placer_.Add("\x80", Picture(9));
  placer_.Add("\xC3", kSerif);
  placer_.Add("\xA9", Picture(9));
  EXPECT_EQ(placer_.End(false), 11);
  EXPECT_TRUE(teller_.pictures.empty());
  EXPECT_EQ(teller_.told.size(), 1U);
  // A line that ends with a picture shows no hyphen, which the measure counts
  // as no width there.
  Begin();
  placer_.Add("bc", kSerif);
  placer_.Add("\x1A", Picture(9));
  EXPECT_EQ(placer_.End(true), 29);
  EXPECT_EQ(teller_.told.size(), 2U);
  // Nor does one that ends with a byte of no width in a picture's style, after
  // a space, which the measure counts in that style.
  Begin();
  placer_.Add("bc ", kSerif);
  placer_.Add("\x80", Picture(9));
  EXPECT_EQ(placer_.End(true), 25);
  EXPECT_EQ(teller_.told.size(), 2U);
  // A space in a picture's style is as wide as a space in style 0.
  Begin();
  placer_.Add("b", kSerif);
  placer_.Add(" ", Picture(9));
  placer_.Add("c", kItalic);
  EXPECT_EQ(placer_.End(false), 27);
  EXPECT_EQ(teller_.Steps(), "0-10 10-15s 15-27");
}

TEST_F(LinePlacerTest, ReportsTheMovementOverAPictureWithItsMarks) {
  Begin();
  placer_.Add("b", kSerif, 1);
  placer_.Add("\x1A", Picture(6), 1);
  placer_.Add("c", kSerif);
  placer_.End(false);
  EXPECT_EQ(teller_.Steps(), "0-10:1 10-16:1 16-26");
  ASSERT_EQ(teller_.steps.size(), 3U);
  EXPECT_EQ(teller_.steps[1].style, Picture(6));
  EXPECT_FALSE(teller_.steps[1].space);
}

// The columns and rows that a glyph's bitmap covers. `right` and `top` are one
// past the last column and the highest row.
struct Area {
  int left = 0;
  int right = 0;
  int bottom = 0;
  int top = 0;

  bool operator==(const Area&) const = default;
};

std::ostream& operator<<(std::ostream& out, const Area& area) {
  return out << "columns " << area.left << " to " << area.right << ", rows " << area.bottom << " to " << area.top;
}

// Returns a glyph whose bitmap begins `left` pixels after the pen, with its top
// `top` pixels above the baseline. The default advance, 0, makes the glyph a
// combining mark.
ImageGlyph Picture(std::uint8_t width, std::uint8_t height, int left, int top, std::uint16_t advance = 0) {
  ImageGlyph glyph = Block(advance, width, height);
  glyph.left = static_cast<std::int8_t>(left);
  glyph.top = static_cast<std::int8_t>(top);
  return glyph;
}

// Faces with combining marks. An x covers columns 1 to 9 of its advance, which
// is 10, and the rows from the baseline to the x-height, which is also 10. An l
// and a t are taller than an x, and a p and a y extend below the baseline. In
// the serif, an f and an l form a ligature, and kerning moves a v 2 pixels
// closer to an o. The font draws the acute wholly before the pen, and most
// other marks around the pen, as most fonts do. The italic has the same letters
// and marks as the serif. The fallback has a mark that both of them lack, and
// in the monospace face, the macron has an advance.
class MarkPlacerTest : public testing::Test {
 protected:
  static constexpr std::uint16_t kRegular = 0;
  static constexpr std::uint16_t kSlanted = 1;
  static constexpr std::uint16_t kMono = 2;

  static std::vector<std::uint8_t> Image() {
    const std::map<std::uint32_t, ImageGlyph> glyphs = {
        {' ', bn::test::Blank(20)},        {0xA0, bn::test::Blank(24)},      {'-', Picture(5, 2, 0, 6, 24)},
        {'x', Picture(8, 10, 1, 10, 40)},  {'l', Picture(8, 16, 1, 16, 40)}, {'p', Picture(8, 14, 1, 10, 40)},
        {'w', Picture(15, 10, 0, 10, 60)}, {'f', Picture(8, 16, 1, 16, 40)}, {'o', Picture(8, 10, 1, 10, 40)},
        {'v', Picture(8, 10, 1, 10, 40)},  {'t', Picture(8, 12, 1, 12, 40)}, {'y', Picture(8, 11, 1, 10, 40)},
        {0x301, Picture(3, 4, -7, 16)},     // An acute: rows 12 to 16.
        {0x304, Picture(6, 2, -3, 14)},     // A macron: rows 12 to 14.
        {0x313, Picture(2, 6, -1, 13)},     // A comma above: rows 7 to 13.
        {0x323, Picture(2, 2, -1, -1)},     // A dot below: rows -3 to -1.
        {0x327, Picture(4, 5, -2, 1)},      // A cedilla: rows -4 to 1.
        {0x338, Picture(6, 18, -3, 15)},    // A long solidus: rows -3 to 15.
        {0x358, Picture(2, 2, 2, 14)},      // A dot above right.
        {0x361, Picture(14, 3, -7, 16)},    // A tie over two letters: rows 13 to 16.
        {0x203F, Picture(14, 3, -7, -1)}};  // A tie that is not a mark.
    ImageFace serif = bn::test::EmptyFace(0, 0);
    serif.glyphs = glyphs;
    serif.kerning[{'o', 'v'}] = -8;
    serif.kerning[{'v', 0x304}] = 12;
    serif.extras = {Picture(20, 16, 0, 16, 80)};
    serif.ligatures = {{.letters = {'f', 'l'}, .extra = 0}};
    ImageFace italic = bn::test::EmptyFace(0, bn::draw::kItalic);
    italic.glyphs = glyphs;
    ImageFace mono = bn::test::EmptyFace(2, 0);
    mono.glyphs = {{'x', Picture(8, 10, 1, 10, 40)}, {0x304, Picture(6, 2, 2, 14, 40)}};
    ImageFace fallback = bn::test::EmptyFace(3, 0);
    fallback.glyphs = {{0x30A, Picture(4, 4, -2, 16)}, {0x3B1, Picture(8, 10, 1, 10, 40)}};
    return bn::test::FontImageBytes({serif, italic, mono, fallback});
  }

  void SetUp() override {
    ASSERT_EQ(fonts_.Open(image_), FontStatus::kOk);
    for (std::uint16_t style = 0; style < 3; ++style) {
      measure_.SetFace(style, fonts_.FaceAt(style));
    }
    measure_.SetFallback(fonts_.FaceAt(3));
  }

  // Places `text` from pen position 100, and returns the area of each glyph's
  // bitmap.
  std::vector<Area> Place(std::string_view text, std::uint16_t style = kRegular, std::uint32_t spread = 0,
                          std::uint16_t spaces = 0, bool hyphen = false) {
    teller_ = {};
    placer_.Begin(teller_, 100, spread, spaces);
    placer_.Add(text, style);
    end_ = placer_.End(hyphen);
    return Areas();
  }

  std::vector<Area> Areas() const {
    std::vector<Area> areas;
    areas.reserve(teller_.told.size());
    for (const Told& one : teller_.told) {
      const int left = one.pen + one.left;
      const int top = one.rise + one.top;
      areas.push_back({.left = left, .right = left + one.width, .bottom = top - one.height, .top = top});
    }
    return areas;
  }

  std::vector<std::uint8_t> image_ = Image();
  FontImage fonts_;
  FaceMeasure measure_;
  LinePlacer placer_{measure_};
  Teller teller_;
  int end_ = 0;
};

TEST_F(MarkPlacerTest, CentersAMarkOnTheColumnsOfItsLetterWhereverTheFontDrawsIt) {
  // An x covers columns 101 to 109, and a w 100 to 115.
  EXPECT_EQ(Place("x\u0304x"), (std::vector<Area>{{101, 109, 0, 10}, {102, 108, 12, 14}, {111, 119, 0, 10}}));
  EXPECT_EQ(Place("x\u0301"), (std::vector<Area>{{101, 109, 0, 10}, {103, 106, 12, 16}}));
  EXPECT_EQ(Place("x\u0323"), (std::vector<Area>{{101, 109, 0, 10}, {104, 106, -3, -1}}));
  EXPECT_EQ(Place("w\u0304"), (std::vector<Area>{{100, 115, 0, 10}, {105, 111, 12, 14}}));
  // On a letter that does not begin the line.
  EXPECT_EQ(Place("w x\u0304").back(), (Area{122, 128, 12, 14}));
}

TEST_F(MarkPlacerTest, PutsAMarkClearOfALetterThatIsTallOrGoesBelowTheBaseline) {
  // The macron is as far above an l as above an x, and the dot is as far below
  // a p as below an x.
  EXPECT_EQ(Place("l\u0304"), (std::vector<Area>{{101, 109, 0, 16}, {102, 108, 18, 20}}));
  EXPECT_EQ(Place("p\u0323"), (std::vector<Area>{{101, 109, -4, 10}, {104, 106, -7, -5}}));
  // A macron above a p and a dot below an l stay in the rows where the font
  // draws them.
  EXPECT_EQ(Place("p\u0304").back(), (Area{102, 108, 12, 14}));
  EXPECT_EQ(Place("l\u0323").back(), (Area{104, 106, -3, -1}));
  // In the rows where the font draws them, the macron would touch a t, and the
  // dot would touch a y.
  EXPECT_EQ(Place("t\u0304"), (std::vector<Area>{{101, 109, 0, 12}, {102, 108, 14, 16}}));
  EXPECT_EQ(Place("y\u0323"), (std::vector<Area>{{101, 109, -1, 10}, {104, 106, -4, -2}}));
  // The font draws the comma above partly in the rows of an x, so the placer
  // raises it until it only touches the letter. A cedilla stays joined to its
  // letter.
  EXPECT_EQ(Place("x\u0313").back(), (Area{104, 106, 10, 16}));
  EXPECT_EQ(Place("x\u0327").back(), (Area{103, 107, -4, 1}));
  EXPECT_EQ(Place("p\u0327").back(), (Area{103, 107, -8, -3}));
}

TEST_F(MarkPlacerTest, LeavesAMarkThroughItsLetterInItsRows) {
  EXPECT_EQ(Place("x\u0338").back(), (Area{102, 108, -3, 15}));
  EXPECT_EQ(Place("l\u0338").back(), (Area{102, 108, -3, 15}));
  EXPECT_EQ(Place("p\u0338").back(), (Area{102, 108, -3, 15}));
}

TEST_F(MarkPlacerTest, StacksTheMarksOfOneLetter) {
  EXPECT_EQ(Place("x\u0304\u0301"), (std::vector<Area>{{101, 109, 0, 10}, {102, 108, 12, 14}, {103, 106, 16, 20}}));
  EXPECT_EQ(Place("l\u0304\u0301"), (std::vector<Area>{{101, 109, 0, 16}, {102, 108, 18, 20}, {103, 106, 22, 26}}));
  EXPECT_EQ(Place("p\u0323\u0323"), (std::vector<Area>{{101, 109, -4, 10}, {104, 106, -7, -5}, {104, 106, -10, -8}}));
  // Marks on opposite sides of a letter do not move each other.
  EXPECT_EQ(Place("l\u0323\u0301"), (std::vector<Area>{{101, 109, 0, 16}, {104, 106, -3, -1}, {103, 106, 18, 22}}));
  // The marks of one letter do not move the marks of the next.
  EXPECT_EQ(Place("l\u0304x\u0304").back(), (Area{112, 118, 12, 14}));
}

TEST_F(MarkPlacerTest, MovesAMarkWithTheSlantOfAnItalicLetter) {
  // A mark moves sideways by a pixel for every five rows between its middle and
  // the letter's, rounded to a whole pixel. The middle of the macron is 8 rows
  // above the middle of the x, and 11 above the middle of the l. The middle of
  // the dot is 7 rows below the middle of the x.
  EXPECT_EQ(Place("x\u0304", kSlanted).back(), (Area{104, 110, 12, 14}));
  EXPECT_EQ(Place("l\u0304", kSlanted).back(), (Area{104, 110, 18, 20}));
  EXPECT_EQ(Place("x\u0323", kSlanted).back(), (Area{103, 105, -3, -1}));
  EXPECT_EQ(Place("x\u0338", kSlanted).back(), (Area{102, 108, -3, 15}));
}

TEST_F(MarkPlacerTest, MovesNoGlyphButTheMark) {
  // The letters and the line's end are at the same positions with marks as
  // without them.
  Place("xlo vp-x", kRegular, 7, 1);
  const std::vector<int> pens = teller_.Pens();
  const int end = end_;
  Place("x\u0304l\u0301\u0323o\u0338 v\u0313p\u0327-x\u0304", kRegular, 7, 1);
  std::vector<int> letters;
  for (const Told& one : teller_.told) {
    if (one.advance != 0) {
      letters.push_back(one.pen);
    }
  }
  EXPECT_EQ(letters, pens);
  EXPECT_EQ(end_, end);
  // A mark does not move the pen, so its movement has no length.
  EXPECT_EQ(teller_.Steps(),
            "100-110 110-110 110-120 120-120 120-120 120-130 130-130 130-142s 142-152 152-152 "
            "152-162 162-162 162-168 168-178 178-178");
}

TEST_F(MarkPlacerTest, PutsAMarkOnItsLetterWhateverMovesThePenBetweenThem) {
  // Kerning moves the v 2 pixels closer to the o. Kerning between the v and the
  // macron adds 3 pixels, which move the x but not the macron.
  EXPECT_EQ(Place("ov\u0304x"),
            (std::vector<Area>{{101, 109, 0, 10}, {109, 117, 0, 10}, {110, 116, 12, 14}, {122, 130, 0, 10}}));
  // Letter spacing goes after the mark.
  measure_.SetLetterSpacing(kRegular, 4);
  EXPECT_EQ(Place("x\u0304x"), (std::vector<Area>{{101, 109, 0, 10}, {102, 108, 12, 14}, {115, 123, 0, 10}}));
}

TEST_F(MarkPlacerTest, PutsAMarkOnTheLastLetterOfALigature) {
  // The l's share is the right half of the ligature's 20 columns.
  EXPECT_EQ(Place("fl\u0304"), (std::vector<Area>{{100, 120, 0, 16}, {112, 118, 18, 20}}));
  EXPECT_EQ(Place("fl\u0323").back(), (Area{114, 116, -3, -1}));
  // A mark on the f prevents the ligature.
  EXPECT_EQ(Place("f\u0304l"), (std::vector<Area>{{101, 109, 0, 16}, {102, 108, 18, 20}, {111, 119, 0, 16}}));
}

TEST_F(MarkPlacerTest, PutsAMarkOnTheAdvanceOfANoBreakSpace) {
  // The no-break space has no bitmap, and its advance is 6 pixels.
  EXPECT_EQ(Place("x\u00A0\u0304x"),
            (std::vector<Area>{{101, 109, 0, 10}, {110, 110, 0, 0}, {110, 116, 12, 14}, {117, 125, 0, 10}}));
}

TEST_F(MarkPlacerTest, LeavesAMarkWithNoLetterBeforeItAtThePen) {
  const Area atTheStart{97, 103, 12, 14};
  EXPECT_EQ(Place("\u0304"), (std::vector<Area>{atTheStart}));
  EXPECT_EQ(Place("\u0304x"), (std::vector<Area>{atTheStart, {101, 109, 0, 10}}));
  // After a space, a character that is not drawn, and an inline picture.
  EXPECT_EQ(Place("x \u0304").back(), (Area{112, 118, 12, 14}));
  EXPECT_EQ(Place("x\u200B\u0304").back(), (Area{107, 113, 12, 14}));
  placer_.Begin(teller_ = {}, 100, 0, 0);
  placer_.Add("x", kRegular);
  placer_.Add("?", bn::layout::PictureStyle(4 * 30));
  placer_.Add("\u0304", kRegular);
  placer_.End(false);
  EXPECT_EQ(Areas().back(), (Area{137, 143, 12, 14}));
  // In a different style from the letter's.
  placer_.Begin(teller_ = {}, 100, 0, 0);
  placer_.Add("x", kRegular);
  placer_.Add("\u0304", kSlanted);
  placer_.End(false);
  EXPECT_EQ(Areas().back(), (Area{107, 113, 12, 14}));
  // After a space or a character that is not drawn, even if an earlier mark had
  // a letter.
  EXPECT_EQ(Place("l\u0304 \u0304").back(), (Area{112, 118, 12, 14}));
  EXPECT_EQ(Place("l\u0304\u200B\u0304").back(), (Area{107, 113, 12, 14}));
  // At the start of a line, even if the previous line ended with a letter.
  Place("l", kRegular, 0, 0, true);
  EXPECT_EQ(Place("\u0304").back(), atTheStart);
}

TEST_F(MarkPlacerTest, LeavesAMarkThatDoesNotGoOnItsLetterAlone) {
  // U+0358 belongs at the letter's upper right, and Unicode classes the tie
  // U+203F as punctuation.
  EXPECT_EQ(Place("l\u0358").back(), (Area{112, 114, 12, 14}));
  EXPECT_EQ(Place("p\u203Fx"), (std::vector<Area>{{101, 109, -4, 10}, {103, 117, -4, -1}, {111, 119, 0, 10}}));
  // A mark over two letters stays between them, and clears the first.
  EXPECT_EQ(Place("x\u0361x"), (std::vector<Area>{{101, 109, 0, 10}, {103, 117, 13, 16}, {111, 119, 0, 10}}));
  EXPECT_EQ(Place("l\u0361x").back(), (Area{111, 119, 0, 10}));
  EXPECT_EQ(Areas()[1], (Area{103, 117, 19, 22}));
}

TEST_F(MarkPlacerTest, PlacesAMarkThatHasAnAdvanceAsALetter) {
  EXPECT_EQ(Place("x\u0304x", kMono), (std::vector<Area>{{101, 109, 0, 10}, {112, 118, 12, 14}, {121, 129, 0, 10}}));
}

TEST_F(MarkPlacerTest, PutsAMarkFromTheFallbackOnALetterOfTheFaceAndTheOtherWayAround) {
  EXPECT_EQ(Place("x\u030A").back(), (Area{103, 107, 12, 16}));
  EXPECT_EQ(Place("l\u030A").back(), (Area{103, 107, 18, 22}));
  EXPECT_EQ(Place("\u03B1\u0304").back(), (Area{102, 108, 12, 14}));
  // Neither face has U+0302, so the placer draws the box of a missing
  // character.
  EXPECT_EQ(Place("x\u0302").back(), (Area{110, 118, 0, 12}));
}

TEST_F(MarkPlacerTest, PutsAMarkOnItsLetterAboveTheirStylesRise) {
  measure_.SetRise(kRegular, 5);
  EXPECT_EQ(Place("l\u0304"), (std::vector<Area>{{101, 109, 5, 21}, {102, 108, 23, 25}}));
  EXPECT_EQ(teller_.steps.back().rise, 5);
}

TEST_F(MarkPlacerTest, PlacesAHyphenAfterAMarkAsAfterItsLetter) {
  Place("x", kRegular, 0, 0, true);
  const int pen = teller_.told.back().pen;
  EXPECT_EQ(Place("x\u0304", kRegular, 0, 0, true).size(), 3U);
  EXPECT_EQ(teller_.told.back().pen, pen);
  EXPECT_EQ(teller_.told.back().rise, 0);
}

TEST_F(LinePlacerTest, DoesNothingBeforeBeginOrAfterEnd) {
  placer_.Add("bbb", kSerif);
  EXPECT_EQ(placer_.End(true), 0);
  EXPECT_TRUE(teller_.told.empty());
  EXPECT_EQ(Place("bb"), 20);
  placer_.Add("bbb", kSerif);
  EXPECT_EQ(placer_.End(true), 20);
  EXPECT_EQ(teller_.told.size(), 2U);
}

// Returns one of `sides` numbers from 0, as a size. The type that the dice
// return has the width of a size on one computer and not on another.
std::size_t Roll(std::mt19937& dice, std::size_t sides) { return dice() % sides; }

// Collects a paragraph's lines.
class Gathered final : public bn::layout::TextLineSink {
 public:
  void OnLine(const bn::layout::TextLine& line) noexcept override { lines.push_back(line); }
  std::vector<bn::layout::TextLine> lines;
};

TEST_F(LinePlacerTest, EndsEveryLineOfALaidOutParagraphAtTheWidthTheSetterReported) {
  bn::layout::Hyphenator hyphenator;
  ASSERT_EQ(hyphenator.Open(bn::hyphenation::BuiltIn().front().table), bn::layout::HyphenStatus::kOk);
  std::vector<bn::layout::LineBreaker::Node> nodes(bn::layout::LineBreaker::kUsualNodes);
  std::vector<bn::layout::ParagraphSetter::Record> records(bn::layout::ParagraphSetter::kUsualRecords);
  bn::layout::ParagraphSetter setter(nodes, records);
  setter.UseHyphenator(&hyphenator);
  // Words of real letters, so that the hyphenator breaks some of them, with the
  // pairs that the face kerns and joins among them. Some of the words have a
  // soft hyphen in them, and some a hyphen-minus that the face kerns with the
  // letter after it, after which a line may end with nothing shown.
  const std::string softened = std::string("con\xC2\xAD") + "fi\xC2\xAD" + "quo";
  const std::vector<std::string> words = {
      "quotation", "fine",   "a",      "afflicted", "hyphenation", "of", "quo",   "fiq",    "uniquely", "office",
      "ba",        "figure", softened, "so",        "photo",       "do", "quiff", "do-quo", "fi-quiff"};
  // The same paragraphs on every run, so that a failure can be reproduced.
  std::mt19937 dice(20261128);  // NOLINT(bugprone-random-generator-seed)
  std::size_t linesSeen = 0;
  std::size_t hyphens = 0;
  std::size_t afterAHyphenMinus = 0;
  std::size_t picturesPlaced = 0;
  for (int paragraph = 0; paragraph < 400; ++paragraph) {
    // Half of the paragraphs have letter spacing: some in the serif, and less
    // than none in the italic.
    measure_.SetLetterSpacing(kSerif, paragraph % 2 == 0 ? std::int16_t{0} : std::int16_t{3});
    measure_.SetLetterSpacing(kItalic, paragraph % 2 == 0 ? std::int16_t{0} : std::int16_t{-2});
    // The text, and the byte at which each style starts: a change of style may
    // come wherever a character begins.
    std::string text;
    std::vector<std::pair<std::size_t, std::uint16_t>> styles = {{0, kSerif}};
    const std::size_t count = 5 + Roll(dice, 40);
    for (std::size_t i = 0; i < count; ++i) {
      if (i != 0) {
        text += ' ';
      }
      const std::size_t which = Roll(dice, words.size());
      const std::string& word = words[which];
      if (Roll(dice, 5) == 0) {
        // A change of style at the start of the word, or inside it where
        // the word is plain letters.
        const std::size_t inside = word.find('\xC2') == std::string::npos ? Roll(dice, word.size()) : 0;
        const auto style = static_cast<std::uint16_t>(styles.back().second == kSerif ? kItalic : kSerif);
        styles.emplace_back(text.size() + inside, style);
      }
      text += word;
      if (Roll(dice, 6) == 0) {
        // An inline picture, 3 to 42 pixels wide: a word of its own,
        // or at the end of a word, which it is then part of.
        const std::uint16_t around = styles.back().second;
        if (Roll(dice, 2) == 0) {
          text += ' ';
        }
        const auto pixels = static_cast<std::uint16_t>(3 + Roll(dice, 40));
        styles.emplace_back(text.size(), bn::layout::PictureStyle(static_cast<std::uint16_t>(4 * pixels)));
        text += '\x1A';
        styles.emplace_back(text.size(), around);
      }
    }
    // Lines wider than the widest word, so that the setter lays out no word one
    // character at a time.
    const auto pixels = static_cast<std::uint32_t>(140 + Roll(dice, 200));
    bn::layout::ParagraphSettings settings;
    settings.widths.rest = static_cast<std::uint16_t>(pixels * 4);
    settings.hyphenPenalty = Roll(dice, 2) == 0 ? 0 : 12100;
    Gathered gathered;
    ASSERT_EQ(setter.Begin(settings, measure_, gathered), bn::layout::ParagraphStatus::kOk);
    for (std::size_t run = 0; run < styles.size(); ++run) {
      const std::size_t end = run + 1 < styles.size() ? styles[run + 1].first : text.size();
      std::string_view piece = std::string_view(text).substr(styles[run].first, end - styles[run].first);
      while (!piece.empty()) {
        piece.remove_prefix(setter.AddText(piece, styles[run].second));
      }
    }
    while (!setter.Finish()) {
    }
    for (const bn::layout::TextLine& line : gathered.lines) {
      if (line.overfull) {
        continue;  // A word wider than the line, laid out a character at a time.
      }
      teller_.told.clear();
      teller_.pictures.clear();
      placer_.Begin(teller_, 3, 0, line.spaces);
      // The line's text a few bytes at a time, each in its style.
      std::size_t run = 0;
      for (std::size_t at = line.begin; at < line.end;) {
        while (run + 1 < styles.size() && styles[run + 1].first <= at) {
          ++run;
        }
        std::size_t until = std::min<std::size_t>(line.end, at + 1 + Roll(dice, 6));
        if (run + 1 < styles.size()) {
          until = std::min(until, styles[run + 1].first);
        }
        placer_.Add(std::string_view(text).substr(at, until - at), styles[run].second);
        at = until;
      }
      const int end = placer_.End(line.hyphen);
      // One picture for each picture's byte on the line, as wide as its style
      // states.
      std::size_t pictures = 0;
      for (std::size_t at = line.begin; at < line.end; ++at) {
        pictures += text[at] == '\x1A' ? 1 : 0;
      }
      EXPECT_EQ(teller_.pictures.size(), pictures);
      picturesPlaced += teller_.pictures.size();
      EXPECT_EQ(end - 3, static_cast<int>(line.width / FaceMeasure::kUnitsToAPixel))
          << "paragraph " << paragraph << ", line " << line.number << ": "
          << text.substr(line.begin, line.end - line.begin) << (line.hyphen ? " (and a hyphen)" : "");
      ++linesSeen;
      hyphens += line.hyphen ? 1 : 0;
      afterAHyphenMinus += !line.hyphen && text[line.end - 1] == '-' ? 1 : 0;
    }
  }
  EXPECT_GT(linesSeen, 1000U);
  EXPECT_GT(hyphens, 100U);
  EXPECT_GT(afterAHyphenMinus, 20U);
  EXPECT_GT(picturesPlaced, 500U);
}

}  // namespace
