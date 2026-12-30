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

// The height of a character's picture, which tells its face: a sans's are a
// pixel taller than a serif's, a bold's two pixels taller than a regular's, and
// an italic's four.
constexpr int HeightIn(std::uint8_t role, std::uint8_t style, int size) { return (size / 2) + role + (2 * style); }
constexpr std::uint8_t kSerif = 0;
constexpr std::uint8_t kSans = 1;

// A page 1000 by 600 pixels, and a fonts image with a serif and a sans, regular,
// bold and italic, at 20 and 30. At 20, each printable character is a block of ink 8
// pixels wide that advances the pen 10, a space advances it 5, and the
// ellipsis is 12 wide. A line is 24 pixels high. The reader reads at 20.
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

  // Has the reader's lines aligned so.
  void Align(bn::layout::Justification justification) {
    choices.justification = justification;
    EXPECT_TRUE(setting.Choose(choices));
  }
  // The left edges of the glyphs whose pictures stand on the baseline of a line
  // in `style` whose top is `top`, in the order they were placed.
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
  Style regular;  // A screen's own, at 20.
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
  // As far to each side of the middle, 200, as the nearer edge is.
  const ScreenText::Room left = ScreenText::Room{.left = 150, .right = 390}.Middle(400);
  EXPECT_EQ(left.left, 150);
  EXPECT_EQ(left.right, 250);
  const ScreenText::Room right = ScreenText::Room{.left = 10, .right = 230}.Middle(400);
  EXPECT_EQ(right.left, 170);
  EXPECT_EQ(right.right, 230);
  // None, where the room does not reach the middle.
  const ScreenText::Room none = ScreenText::Room{.left = 210, .right = 390}.Middle(400);
  EXPECT_EQ(none.left, none.right);
}

TEST(ScreenText, PlacesALineFromEitherEdgeOfItsRoomOrCenteredInIt) {
  Fixture fixture;
  ScreenText& text = fixture.text;
  // Three letters reach 28 pixels from the first one's pen, and the room is 101
  // wide, so 73 are left over.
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
    // Five letters reach 48 pixels. The third ends at 78, inside a room that
    // ends there, and the fourth at 88. A line too long for its room begins at
    // its left edge however it is aligned.
    const Room at = fixture.text.Place(fixture.panel, "abcde", fixture.regular, {.left = 50, .right = 78}, 100, align);
    EXPECT_EQ(fixture.LeftsOn(fixture.regular, 100), (std::vector<int>{50, 60, 70}));
    EXPECT_EQ(at.left, 50);
    EXPECT_EQ(at.right, 98);
  }
}

TEST(ScreenText, EndsATextTooLongForItsRoomWithAnEllipsis) {
  Fixture fixture;
  ScreenText& text = fixture.text;
  // "ab cd" reaches 43 pixels: it fits in 43. In 42, "ab c" and the ellipsis
  // would reach 47, so the text is cut after "ab", without the space.
  text.PlaceShortened(fixture.panel, "ab cd", fixture.regular, {.left = 100, .right = 143}, 100);
  EXPECT_EQ(fixture.LeftsOn(fixture.regular, 100), (std::vector<int>{100, 110, 125, 135}));
  text.PlaceShortened(fixture.panel, "ab cd", fixture.regular, {.left = 100, .right = 142}, 200);
  EXPECT_EQ(fixture.LeftsOn(fixture.regular, 200), (std::vector<int>{100, 110, 120}));
  EXPECT_EQ(fixture.panel.Glyphs().back().width, 12);
  // What is left, 32 wide, is aligned in its room.
  text.PlaceShortened(fixture.panel, "ab cd", fixture.regular, {.left = 100, .right = 142}, 300, Align::kRight);
  EXPECT_EQ(fixture.LeftsOn(fixture.regular, 300), (std::vector<int>{110, 120, 130}));
  // The ellipsis alone is 12 wide, and nothing fits in less.
  text.PlaceShortened(fixture.panel, "ab cd", fixture.regular, {.left = 100, .right = 112}, 400);
  EXPECT_EQ(fixture.LeftsOn(fixture.regular, 400), (std::vector<int>{100}));
  text.PlaceShortened(fixture.panel, "ab cd", fixture.regular, {.left = 100, .right = 111}, 500);
  EXPECT_TRUE(fixture.LeftsOn(fixture.regular, 500).empty());
}

TEST(ScreenText, ShortensATextLongerThanItReadsAtAWholeCharacter) {
  Fixture fixture;
  // As many bytes as PlaceShortened() reads, in characters of two bytes, after
  // one of one byte: the last character it begins to read ends past them.
  std::string text = "a";
  while (text.size() <= ScreenText::kMostShortenedBytes) {
    text += "\xC3\xA9";
  }
  ASSERT_EQ(text.size(), ScreenText::kMostShortenedBytes + 1);
  fixture.text.PlaceShortened(fixture.panel, text, fixture.regular, {.left = 0, .right = 1000}, 100);
  // The first character, the 79 of two bytes that end within those bytes, and
  // the ellipsis, although the whole text would fit.
  EXPECT_EQ(fixture.text.Width(text, fixture.regular), 808);
  EXPECT_EQ(fixture.LeftsOn(fixture.regular, 100).size(), 81U);
  EXPECT_EQ(fixture.panel.Glyphs().back().width, 12);
}

TEST(ScreenText, BreaksATextIntoAsManyLinesAsEndAboveTheBottom) {
  Fixture fixture;
  ScreenText& text = fixture.text;
  // Words of three letters reach 28 pixels, and two of them 63, so two fit in a
  // room of 63 and one in a room of 62. Spaces at a line's ends go with it.
  const std::string_view words = "  abc abc  abc abc abc ";
  const Room room{.left = 10, .right = 73};
  EXPECT_EQ(text.CountLines(words, fixture.regular, room), 3);
  EXPECT_EQ(text.CountLines(words, fixture.regular, {.left = 10, .right = 72}), 5);
  EXPECT_EQ(text.CountLines("   ", fixture.regular, room), 0);
  EXPECT_EQ(text.PlaceLines(fixture.panel, words, fixture.regular, room, 100, 172), 3);
  EXPECT_EQ(fixture.LeftsOn(fixture.regular, 100), (std::vector<int>{10, 20, 30, 45, 55, 65}));
  EXPECT_EQ(fixture.LeftsOn(fixture.regular, 148), (std::vector<int>{10, 20, 30}));
  // A pixel less, and the third line would end below the bottom.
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

// ---- A paragraph as a page has it ----

// A setter, and the memory that it works in.
struct Setter {
  std::vector<bn::layout::LineBreaker::Node> nodes =
      std::vector<bn::layout::LineBreaker::Node>(bn::layout::LineBreaker::kUsualNodes);
  std::vector<bn::layout::ParagraphSetter::Record> records =
      std::vector<bn::layout::ParagraphSetter::Record>(bn::layout::ParagraphSetter::kUsualRecords);
  bn::layout::ParagraphSetter setter{nodes, records};
};

// Letters are 8 wide and 10 apart, and a space moves the pen 5, so "aaaa aaaa"
// is 85 wide by its glyphs' advances.
TEST(ScreenText, PlacesAParagraphWithItsLinesAlignedAsTheReaderChose) {
  using bn::layout::Justification;
  for (const Justification chosen : {Justification::kRagged, Justification::kAsTheBook, Justification::kJustified}) {
    Fixture fixture;
    Setter page;
    fixture.Align(chosen);
    const Style style = fixture.text.ReadingStyle();
    // Two words to a line, with 15 pixels left over, and two short ones on the
    // last.
    fixture.text.PlaceParagraph(fixture.panel, "aaaa aaaa aaaa aaaa aa aa", {.setter = &page.setter},
                                {.left = 50, .right = 150}, 100, 600);
    const std::int32_t second = chosen == Justification::kJustified ? 110 : 95;
    const std::vector<int> line = {50, 60, 70, 80, second, second + 10, second + 20, second + 30};
    EXPECT_EQ(fixture.LeftsOn(style, 100), line);
    EXPECT_EQ(fixture.LeftsOn(style, 124), line);
    // Nothing widens the last line.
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
  // "hyphenation" is 110 wide: too wide for the room that "a " leaves it, and
  // for a line of 100.
  const Room room{.left = 50, .right = 150};
  fixture.text.PlaceParagraph(fixture.panel, "a hyphenation", {.setter = &page.setter, .hyphenator = &hyphenator}, room,
                              100, 600);
  // "a hyphen-" and "ation": each of the two words' letters, and the hyphen.
  EXPECT_EQ(fixture.LeftsOn(style, 100).size(), 1U + 6U + 1U);
  EXPECT_EQ(fixture.LeftsOn(style, 124).size(), 5U);
}

TEST(ScreenText, PlacesAParagraphsLinesAsFarAsTheBottomAndCutsNoneOffAtTheRoomsEdge) {
  Fixture fixture;
  Setter page;
  const Style style = fixture.text.ReadingStyle();
  // The ellipsis is 12 wide and moves the pen 10, so a line that ends with it is
  // as wide as the room by its advances, and its picture reaches 2 pixels past
  // the edge, as it does on a page.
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
  // Two 24-pixel lines fit, ending at 592. At that height each corner
  // needs 34 pixels. Two four-letter words need 85 pixels together and
  // must wrap in the 66 left between the corner and the right margin.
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
