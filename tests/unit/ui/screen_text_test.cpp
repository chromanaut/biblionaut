#include "ui/screen_text.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "clock_fakes.h"
#include "display_fakes.h"
#include "draw/font.h"
#include "font_image.h"
#include "hw/plane_panel.h"
#include "hyphenation/built_in.h"
#include "layout/face_measure.h"
#include "layout/face_setting.h"
#include "layout/hyphenator.h"
#include "layout/line_breaker.h"
#include "layout/paragraph_setter.h"
#include "layout/reading_choices.h"
#include "ui/glyph_panel.h"

namespace {

using bn::test::SteppingClock;
using bn::ui::ScreenText;
using Align = ScreenText::Align;
using Placed = bn::ui::GlyphPanel::Placed;
using Room = ScreenText::Room;
using Style = ScreenText::Style;
using Slant = ScreenText::Slant;
using Weight = ScreenText::Weight;

// Returns the height of a character's bitmap, which identifies its face: the
// sans is one pixel taller than the serif, and the bold and the italic are two
// and four pixels taller than the regular.
constexpr int HeightIn(std::uint8_t role, std::uint8_t style, int size) { return (size / 2) + role + (2 * style); }
constexpr std::uint8_t kSerif = 0;
constexpr std::uint8_t kSans = 1;

// A page of 1000 by 600 pixels, and a fonts image with a serif and a sans in
// regular, bold, and italic, at the sizes 20 and 30. At 20, each printable
// character is a block 8 pixels wide with an advance of 10, a space has an
// advance of 5, the ellipsis is 12 wide, and a line is 24 high. The reader's
// size is 20.
struct Fixture {
  explicit Fixture(bn::layout::BodyClass body = bn::layout::BodyClass::kUndetermined,
                   bn::draw::FaceRole kind = bn::draw::FaceRole::kSerif,
                   const std::vector<std::uint8_t>& roles = {kSerif, kSans}, std::uint16_t cornerRadius = 0) {
    std::vector<bn::test::ImageFace> faces;
    for (const std::uint8_t role : roles) {
      for (const std::uint16_t size : {std::uint16_t{20}, std::uint16_t{30}}) {
        for (const std::uint8_t style : {std::uint8_t{0}, bn::draw::kBold, bn::draw::kItalic}) {
          bn::test::ImageFace face = bn::test::EmptyFace(role, style, size);
          face.lineHeight = static_cast<std::uint16_t>(size * 6 / 5);
          const auto advance = static_cast<std::uint16_t>(size * 2);
          const auto width = static_cast<std::uint8_t>(size * 2 / 5);
          const auto height = static_cast<std::uint8_t>(HeightIn(role, style, size));
          for (std::uint32_t letter = '!'; letter <= '~'; ++letter) {
            face.glyphs[letter] = bn::test::Block(advance, width, height, 3);
          }
          face.glyphs[0xE9] = bn::test::Block(advance, width, height, 3);
          face.glyphs[0x2026] = bn::test::Block(advance, static_cast<std::uint8_t>(width + 4), height, 3);
          face.glyphs[' '] = bn::test::Blank(size);
          faces.push_back(face);
        }
      }
    }
    image = bn::test::FontImageBytes(faces);
    EXPECT_EQ(fonts.Open(std::span<const std::uint8_t>(image)), bn::draw::FontStatus::kOk);
    choices.kind = kind;
    choices.size = 20;
    choices.body = body;
    choices.pageWidth = 1000;
    choices.pageHeight = 600;
    EXPECT_TRUE(setting.Choose(choices));
    display.present = true;
    display.levels = 4;
    display.Resize({.width = 1000, .height = 600, .cornerRadius = cornerRadius});
    EXPECT_TRUE(panel.Start());
    regular = text.StyleAt(20, Weight::kRegular);
  }

  // Sets the alignment that the reader chose.
  void Align(bn::layout::Justification justification) {
    choices.justification = justification;
    EXPECT_TRUE(setting.Choose(choices));
  }
  // Returns the left edges of the glyphs on the line in `style` whose top is
  // `top`, in the order in which the code placed them.
  std::vector<int> LeftsOn(const Style& style, std::int32_t top) const {
    std::vector<int> lefts;
    for (const Placed& glyph : panel.Glyphs()) {
      if (glyph.y + glyph.height == top + style.baseline) {
        lefts.push_back(glyph.x);
      }
    }
    return lefts;
  }

  std::vector<std::uint8_t> image;
  bn::draw::FontImage fonts;
  bn::layout::FaceMeasure measure;
  bn::layout::FaceSetting setting{fonts, measure};
  bn::layout::ReadingChoices choices;
  SteppingClock clock;
  bn::test::FakeDisplay display;
  bn::hw::PlanePanel planes{display, clock};
  bn::ui::GlyphPanel panel{planes, clock, fonts};
  ScreenText text{setting, measure};
  Style regular;  // The style of a screen's own text, at 20.
};

TEST(ScreenText, KeepsTheInterfaceOutOfTheBookAndTheReadingFamilies) {
  using bn::draw::FaceRole;
  for (const auto kind : {FaceRole::kSerif, FaceRole::kSans}) {
    Fixture fixture(bn::layout::BodyClass::kUndetermined, kind, {kSerif, kSans, 4});
    auto& text = fixture.text;
    const auto face = [&](Style style) { return fixture.measure.FaceOf(style.number); };
    EXPECT_EQ(face(text.StyleAt(29, Weight::kBold)).Role(), FaceRole::kUi);
    EXPECT_EQ(face(text.StyleAt(29, Weight::kBold)).Style(), bn::draw::kBold);
    EXPECT_EQ(face(text.StyleAt(29, Weight::kRegular)).Size(), 30);
    EXPECT_EQ(face(text.PageChromeStyle()).Role(), FaceRole::kUi);
    EXPECT_EQ(face(text.PageChromeStyle()).Size(), 20);
    EXPECT_EQ(face(text.ReadingStyle()).Role(), kind);
    EXPECT_EQ(fixture.setting.Catalog().Count(FaceRole::kSans), 1);
    EXPECT_EQ(fixture.setting.Catalog().Count(FaceRole::kUi), 0);
  }
}

TEST(ScreenText, InterfaceAndReadingTextCanUseDifferentSansFamilies) {
  auto screen = bn::test::EmptyFace(kSans, 0, 20);
  screen.glyphs['a'] = bn::test::Block(40, 10, 4);
  auto body = bn::test::EmptyFace(kSans, 0, 30);
  body.glyphs['a'] = bn::test::Block(64, 16, 4);
  const auto bytes = bn::test::FontImageBytes({screen, body});
  bn::draw::FontImage image;
  ASSERT_EQ(image.Open(bytes), bn::draw::FontStatus::kOk);
  constexpr std::uint8_t kFamilies[]{0, 1};
  bn::layout::FaceMeasure measure;
  bn::layout::FaceSetting setting(image, measure, kFamilies);
  ScreenText text(setting, measure);
  const bn::layout::ReadingChoices choices{
      .kind = bn::draw::FaceRole::kSans, .size = 20, .pageWidth = 400, .spacing = {}};
  ASSERT_TRUE(setting.Choose(choices, {bn::draw::FaceRole::kSans, 1}));
  EXPECT_EQ(text.Width("a", text.ReadingStyle()), 16);
  EXPECT_EQ(text.Width("a", text.StyleAt(20, Weight::kRegular)), 10);
  ASSERT_TRUE(setting.Choose(choices));
  EXPECT_EQ(text.Width("a", text.ReadingStyle()), 10);
  EXPECT_EQ(text.Width("a", text.StyleAt(20, Weight::kRegular)), 10);
}

TEST(ScreenText, FindsTheWidestRoomAroundThePagesMiddle) {
  // The middle of the page is 200.
  const ScreenText::Room left = ScreenText::Room{.left = 150, .right = 390}.Middle(400);
  EXPECT_EQ(left.left, 150);
  EXPECT_EQ(left.right, 250);
  const ScreenText::Room right = ScreenText::Room{.left = 10, .right = 230}.Middle(400);
  EXPECT_EQ(right.left, 170);
  EXPECT_EQ(right.right, 230);
  // This room does not reach the middle.
  const ScreenText::Room none = ScreenText::Room{.left = 210, .right = 390}.Middle(400);
  EXPECT_EQ(none.left, none.right);
}

TEST(ScreenText, PlacesALineFromEitherEdgeOfItsRoomOrCenteredInIt) {
  Fixture fixture;
  ScreenText& text = fixture.text;
  // The text is 28 pixels wide and the room 101, so 73 are left over.
  EXPECT_EQ(text.Width("abc", fixture.regular), 28);
  EXPECT_EQ(text.Width("", fixture.regular), 0);
  const Room room{.left = 50, .right = 151};
  const Room left = text.Place(fixture.panel, "abc", fixture.regular, room, 100);
  const Room center = text.Place(fixture.panel, "abc", fixture.regular, room, 200, Align::kCenter);
  const Room right = text.Place(fixture.panel, "abc", fixture.regular, room, 300, Align::kRight);
  EXPECT_EQ(fixture.LeftsOn(fixture.regular, 100), (std::vector<int>{50, 60, 70}));
  EXPECT_EQ(fixture.LeftsOn(fixture.regular, 200), (std::vector<int>{86, 96, 106}));
  EXPECT_EQ(fixture.LeftsOn(fixture.regular, 300), (std::vector<int>{123, 133, 143}));
  EXPECT_EQ(left.left, 50);
  EXPECT_EQ(left.right, 78);
  EXPECT_EQ(center.left, 86);
  EXPECT_EQ(center.right, 114);
  EXPECT_EQ(right.left, 123);
  EXPECT_EQ(right.right, 151);
}

TEST(ScreenText, CutsALineOffWhereItsNextGlyphWouldCrossTheRoomsRightEdge) {
  for (const Align align : {Align::kLeft, Align::kCenter, Align::kRight}) {
    Fixture fixture;
    // The third letter ends at 78, where the room ends, and the fourth at 88.
    // All five letters are 48 pixels wide.
    const Room at = fixture.text.Place(fixture.panel, "abcde", fixture.regular, {.left = 50, .right = 78}, 100, align);
    EXPECT_EQ(fixture.LeftsOn(fixture.regular, 100), (std::vector<int>{50, 60, 70}));
    EXPECT_EQ(at.left, 50);
    EXPECT_EQ(at.right, 98);
  }
}

TEST(ScreenText, EndsATextTooLongForItsRoomWithAnEllipsis) {
  Fixture fixture;
  ScreenText& text = fixture.text;
  // "ab cd" is 43 pixels wide. In 42 pixels, "ab c" and the ellipsis would be
  // 47 wide, so the text ends after "ab", without the space.
  text.PlaceShortened(fixture.panel, "ab cd", fixture.regular, {.left = 100, .right = 143}, 100);
  EXPECT_EQ(fixture.LeftsOn(fixture.regular, 100), (std::vector<int>{100, 110, 125, 135}));
  text.PlaceShortened(fixture.panel, "ab cd", fixture.regular, {.left = 100, .right = 142}, 200);
  EXPECT_EQ(fixture.LeftsOn(fixture.regular, 200), (std::vector<int>{100, 110, 120}));
  EXPECT_EQ(fixture.panel.Glyphs().back().width, 12);
  // The shortened text is 32 pixels wide.
  text.PlaceShortened(fixture.panel, "ab cd", fixture.regular, {.left = 100, .right = 142}, 300, Align::kRight);
  EXPECT_EQ(fixture.LeftsOn(fixture.regular, 300), (std::vector<int>{110, 120, 130}));
  // The ellipsis alone is 12 pixels wide.
  text.PlaceShortened(fixture.panel, "ab cd", fixture.regular, {.left = 100, .right = 112}, 400);
  EXPECT_EQ(fixture.LeftsOn(fixture.regular, 400), (std::vector<int>{100}));
  text.PlaceShortened(fixture.panel, "ab cd", fixture.regular, {.left = 100, .right = 111}, 500);
  EXPECT_TRUE(fixture.LeftsOn(fixture.regular, 500).empty());
}

TEST(ScreenText, ShortensATextLongerThanItReadsAtAWholeCharacter) {
  Fixture fixture;
  // One character of one byte, and then characters of two bytes, so that the
  // last character that begins in the first kMostShortenedBytes ends past them.
  std::string text = "a";
  while (text.size() <= ScreenText::kMostShortenedBytes) {
    text += "\xC3\xA9";
  }
  ASSERT_EQ(text.size(), ScreenText::kMostShortenedBytes + 1);
  fixture.text.PlaceShortened(fixture.panel, text, fixture.regular, {.left = 0, .right = 1000}, 100);
  // The first character, 79 characters of two bytes, and the ellipsis. The
  // whole text would fit in the room.
  EXPECT_EQ(fixture.text.Width(text, fixture.regular), 808);
  EXPECT_EQ(fixture.LeftsOn(fixture.regular, 100).size(), 81U);
  EXPECT_EQ(fixture.panel.Glyphs().back().width, 12);
}

TEST(ScreenText, BreaksATextIntoAsManyLinesAsEndAboveTheBottom) {
  Fixture fixture;
  ScreenText& text = fixture.text;
  // One word is 28 pixels wide, and two are 63.
  const std::string_view words = "  abc abc  abc abc abc ";
  const Room room{.left = 10, .right = 73};
  EXPECT_EQ(text.CountLines(words, fixture.regular, room), 3);
  EXPECT_EQ(text.CountLines(words, fixture.regular, {.left = 10, .right = 72}), 5);
  EXPECT_EQ(text.CountLines("   ", fixture.regular, room), 0);
  EXPECT_EQ(text.PlaceLines(fixture.panel, words, fixture.regular, room, 100, 172), 3);
  EXPECT_EQ(fixture.LeftsOn(fixture.regular, 100), (std::vector<int>{10, 20, 30, 45, 55, 65}));
  EXPECT_EQ(fixture.LeftsOn(fixture.regular, 148), (std::vector<int>{10, 20, 30}));
  // The third line would end one pixel below the bottom.
  fixture.panel.Clear();
  EXPECT_EQ(text.PlaceLines(fixture.panel, words, fixture.regular, room, 100, 171), 2);
  EXPECT_TRUE(fixture.LeftsOn(fixture.regular, 148).empty());
  // Each line is aligned by itself.
  fixture.panel.Clear();
  EXPECT_EQ(text.PlaceLines(fixture.panel, words, fixture.regular, room, 100, 600, Align::kRight), 3);
  EXPECT_EQ(fixture.LeftsOn(fixture.regular, 148), (std::vector<int>{45, 55, 65}));
}

TEST(ScreenText, GivesAWordTooLongForALineALineOfItsOwnAndCutsItOff) {
  Fixture fixture;
  const Room room{.left = 10, .right = 40};
  EXPECT_EQ(fixture.text.PlaceLines(fixture.panel, "a abcdef b", fixture.regular, room, 100, 600), 3);
  EXPECT_EQ(fixture.LeftsOn(fixture.regular, 100), (std::vector<int>{10}));
  EXPECT_EQ(fixture.LeftsOn(fixture.regular, 124), (std::vector<int>{10, 20, 30}));
  EXPECT_EQ(fixture.LeftsOn(fixture.regular, 148), (std::vector<int>{10}));
}

TEST(ScreenText, StylesTextInEachWeightAndSlantAtTheNearestSizeThatTheImageHas) {
  Fixture fixture;
  ScreenText& text = fixture.text;
  struct Case {
    Style style;
    int size = 0;
    std::uint8_t face = 0;
  };
  const Room room{.left = 0, .right = 400};
  for (const Case& one :
       {Case{.style = text.StyleAt(20, Weight::kRegular), .size = 20, .face = 0},
        Case{.style = text.StyleAt(22, Weight::kBold), .size = 20, .face = bn::draw::kBold},
        Case{.style = text.StyleAt(20, Weight::kRegular, Slant::kItalic), .size = 20, .face = bn::draw::kItalic},
        Case{.style = text.StyleAt(29, Weight::kRegular), .size = 30, .face = 0},
        Case{.style = text.StyleAt(90, Weight::kBold), .size = 30, .face = bn::draw::kBold}}) {
    fixture.panel.Clear();
    text.Place(fixture.panel, "a", one.style, room, 100);
    ASSERT_EQ(fixture.panel.Glyphs().size(), 1U);
    EXPECT_EQ(fixture.panel.Glyphs()[0].height, HeightIn(kSans, one.face, one.size));
    EXPECT_EQ(one.style.lineHeight, one.size * 6 / 5);
  }
}

TEST(ScreenText, IsInTheSansAndReadingTextInTheTypefaceTheReaderChoseWhateverTheBooksBodyIsIn) {
  using bn::draw::FaceRole;
  using bn::layout::BodyClass;
  for (const BodyClass body : {BodyClass::kUndetermined, BodyClass::kSerif, BodyClass::kSans}) {
    for (const FaceRole kind : {FaceRole::kSerif, FaceRole::kSans}) {
      Fixture fixture(body, kind);
      const auto heightIn = [&fixture](const Style& style) {
        fixture.panel.Clear();
        fixture.text.Place(fixture.panel, "a", style, {.left = 0, .right = 400}, 100);
        return fixture.panel.Glyphs().empty() ? 0 : int{fixture.panel.Glyphs()[0].height};
      };
      const std::uint8_t reading = kind == FaceRole::kSans ? kSans : kSerif;
      EXPECT_EQ(heightIn(fixture.text.StyleAt(20, Weight::kRegular)), HeightIn(kSans, 0, 20));
      EXPECT_EQ(heightIn(fixture.text.ReadingStyle()), HeightIn(reading, 0, 20));
      EXPECT_EQ(heightIn(fixture.text.PageChromeStyle()), HeightIn(reading, 0, 20));
    }
  }
}

TEST(ScreenText, IsInTheReadersTypefaceWhereTheImageHasNoSans) {
  Fixture fixture(bn::layout::BodyClass::kSerif, bn::draw::FaceRole::kSerif, {kSerif});
  fixture.text.Place(fixture.panel, "a", fixture.regular, {.left = 0, .right = 400}, 100);
  ASSERT_EQ(fixture.panel.Glyphs().size(), 1U);
  EXPECT_EQ(fixture.panel.Glyphs()[0].height, HeightIn(kSerif, 0, 20));
}

// ---- PlaceParagraph() ----

// A paragraph setter and its memory.
struct Setter {
  std::vector<bn::layout::LineBreaker::Node> nodes =
      std::vector<bn::layout::LineBreaker::Node>(bn::layout::LineBreaker::kUsualNodes);
  std::vector<bn::layout::ParagraphSetter::Record> records =
      std::vector<bn::layout::ParagraphSetter::Record>(bn::layout::ParagraphSetter::kUsualRecords);
  bn::layout::ParagraphSetter setter{nodes, records};
};

TEST(ScreenText, PlacesAParagraphWithItsLinesAlignedAsTheReaderChose) {
  using bn::layout::Justification;
  for (const Justification chosen : {Justification::kRagged, Justification::kAsTheBook, Justification::kJustified}) {
    Fixture fixture;
    Setter page;
    fixture.Align(chosen);
    const Style style = fixture.text.ReadingStyle();
    // Two words of four letters have advances of 85 pixels, so each of the
    // first two lines has 15 left over.
    fixture.text.PlaceParagraph(fixture.panel, "aaaa aaaa aaaa aaaa aa aa", {.setter = &page.setter},
                                {.left = 50, .right = 150}, 100, 600);
    const std::int32_t second = chosen == Justification::kJustified ? 110 : 95;
    const std::vector<int> line = {50, 60, 70, 80, second, second + 10, second + 20, second + 30};
    EXPECT_EQ(fixture.LeftsOn(style, 100), line);
    EXPECT_EQ(fixture.LeftsOn(style, 124), line);
    // The setter does not justify the last line.
    EXPECT_EQ(fixture.LeftsOn(style, 148), (std::vector<int>{50, 60, 75, 85}));
    EXPECT_EQ(fixture.panel.Glyphs().size(), 20U);
  }
}

TEST(ScreenText, BreaksAParagraphsWordsAsAPageDoes) {
  Fixture fixture;
  Setter page;
  bn::layout::Hyphenator hyphenator;
  ASSERT_EQ(hyphenator.Open(bn::hyphenation::BuiltIn().front().table), bn::layout::HyphenStatus::kOk);
  const Style style = fixture.text.ReadingStyle();
  // "hyphenation" is 110 wide, which is too wide for a line.
  const Room room{.left = 50, .right = 150};
  fixture.text.PlaceParagraph(fixture.panel, "a hyphenation", {.setter = &page.setter, .hyphenator = &hyphenator}, room,
                              100, 600);
  // "a hyphen-" and "ation".
  EXPECT_EQ(fixture.LeftsOn(style, 100).size(), 1U + 6U + 1U);
  EXPECT_EQ(fixture.LeftsOn(style, 124).size(), 5U);
}

TEST(ScreenText, PlacesAParagraphsLinesAsFarAsTheBottomAndCutsNoneOffAtTheRoomsEdge) {
  Fixture fixture;
  Setter page;
  const Style style = fixture.text.ReadingStyle();
  // The ellipsis is 12 pixels wide but has an advance of 10. By its advances, a
  // line that ends with it is exactly as wide as the room, and its bitmap
  // extends 2 pixels past the edge.
  const std::string line = "aaaa\xE2\x80\xA6";
  fixture.text.PlaceParagraph(fixture.panel, line + " " + line + " " + line, {.setter = &page.setter},
                              {.left = 50, .right = 100}, 100, 147);
  EXPECT_EQ(fixture.LeftsOn(style, 100), (std::vector<int>{50, 60, 70, 80, 90}));
  // A second line would end at 148, below the bottom.
  EXPECT_EQ(fixture.panel.Glyphs().size(), 5U);
  fixture.panel.Clear();
  fixture.text.PlaceParagraph(fixture.panel, line + " " + line + " " + line, {.setter = &page.setter},
                              {.left = 50, .right = 100}, 100, 148);
  EXPECT_EQ(fixture.panel.Glyphs().size(), 10U);
}

TEST(ScreenText, FitsThePreviewToTheLastCompleteLineAboveTheLowerCorners) {
  Fixture fixture(bn::layout::BodyClass::kUndetermined, bn::draw::FaceRole::kSerif, {kSerif, kSans}, 64);
  Setter page;
  const Style style = fixture.text.ReadingStyle();
  // Two lines fit, and the second ends at 592, where the corner needs an inset
  // of 34 pixels. That leaves 66 pixels for a line, and two words need 85.
  fixture.text.PlaceParagraph(fixture.panel, "aaaa aaaa", {.setter = &page.setter}, {.left = 10, .right = 100}, 544,
                              598);
  EXPECT_EQ(fixture.LeftsOn(style, 544), (std::vector<int>{34, 44, 54, 64}));
  EXPECT_EQ(fixture.LeftsOn(style, 568), (std::vector<int>{34, 44, 54, 64}));
}

TEST(ScreenText, PlacesAParagraphInPlainLinesWithNoSetter) {
  Fixture fixture;
  fixture.Align(bn::layout::Justification::kJustified);
  const Style style = fixture.text.ReadingStyle();
  fixture.text.PlaceParagraph(fixture.panel, "aaaa aaaa aaaa", {}, {.left = 50, .right = 150}, 100, 600);
  EXPECT_EQ(fixture.LeftsOn(style, 100), (std::vector<int>{50, 60, 70, 80, 95, 105, 115, 125}));
  EXPECT_EQ(fixture.LeftsOn(style, 124), (std::vector<int>{50, 60, 70, 80}));
}

}  // namespace
