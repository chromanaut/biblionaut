#include "reader/book_menu.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "core/clock.h"
#include "core/input.h"
#include "core/light.h"
#include "core/trace_stream.h"
#include "display_fakes.h"
#include "draw/font.h"
#include "font_image.h"
#include "hw/plane_panel.h"
#include "layout/face_measure.h"
#include "layout/face_setting.h"
#include "layout/reading_choices.h"
#include "light_fakes.h"
#include "reader/actions.h"
#include "reader/controls.h"
#include "reader/glyph_panel.h"
#include "reader/menu.h"
#include "reader/menu_drawer.h"
#include "reader/settings_file.h"
#include "stream_fakes.h"
#include "trace_fakes.h"

namespace {

using bn::draw::FaceRole;
using bn::layout::Justification;
using bn::reader::Action;
using bn::reader::BookMenu;
using bn::reader::BookPress;
using bn::reader::SleepScreen;
using Took = BookMenu::Took;

// A screen that keeps what the menu chooses, as the book viewer does, and
// records each call that chooses. It can lay out text in the sans only
// where `hasSans` is set.
class KeepingOwner final : public BookMenu::Owner {
 public:
  BookMenu::Chosen MenuChosen() const noexcept override {
    return {.kind = kind,
            .size = size,
            .sizes = sizes,
            .justification = justification,
            .sleepScreen = sleepScreen,
            .books = books,
            .book = book};
  }
  bool MenuHasKind(FaceRole asked) const noexcept override { return asked == FaceRole::kSerif || hasSans; }
  void MenuChooseSize(std::uint16_t chosen) noexcept override {
    calls.push_back("size " + std::to_string(chosen));
    size = chosen;
  }
  bool MenuChooseKind(FaceRole chosen) noexcept override {
    calls.emplace_back(chosen == FaceRole::kSans ? "kind sans" : "kind serif");
    if (!MenuHasKind(chosen)) {
      return false;
    }
    kind = chosen;
    return true;
  }
  void MenuChooseJustification(Justification chosen) noexcept override {
    calls.push_back(std::string("justification ") + bn::layout::JustificationName(chosen));
    justification = chosen;
  }
  void MenuChooseSleepScreen(SleepScreen chosen) noexcept override {
    calls.push_back(std::string("sleep screen ") + bn::reader::SleepScreenName(chosen));
    sleepScreen = chosen;
  }
  void MenuChooseBook(std::size_t index) noexcept override {
    calls.push_back("book " + std::to_string(index));
    book = index;
  }
  void MenuKeepLight(std::uint8_t position) noexcept override { calls.push_back("light " + std::to_string(position)); }

  FaceRole kind = FaceRole::kSerif;
  std::uint16_t size = 30;
  std::vector<std::uint16_t> sizes = {24, 30, 36};
  bool hasSans = true;
  Justification justification = Justification::kRagged;
  SleepScreen sleepScreen = SleepScreen::kCover;
  std::vector<std::string> books = {"Emma.epub", "Persuasion.EPUB", "x"};
  std::size_t book = 1;
  std::vector<std::string> calls;
};

// A menu over a keeping owner, with the lines it logs.
struct Fixture {
  // Passes the menu a press that asks for `action`, and returns what it did.
  Took Press(Action action) { return menu.Take(BookPress{.action = action}); }
  // Presses next `times` times, and then select.
  Took Select(std::size_t times) {
    for (std::size_t i = 0; i < times; ++i) {
      EXPECT_EQ(Press(Action::kNext), Took::kChanged);
    }
    return Press(Action::kSelect);
  }
  // The labels of the list shown.
  std::vector<std::string> Labels() const {
    std::vector<std::string> labels;
    labels.reserve(menu.ShownCount());
    for (std::size_t i = 0; i < menu.ShownCount(); ++i) {
      labels.push_back(menu.ShownLabel(i));
    }
    return labels;
  }
  // The lines of text logged so far.
  std::vector<std::string> Lines() const {
    std::vector<std::string> lines;
    for (const bn::test::StreamItem& item : bn::test::ParseStream(sink.received)) {
      if (item.isFrame && item.type == bn::core::FrameType::kText) {
        lines.push_back(item.Text());
      }
    }
    return lines;
  }

  bn::test::TraceFixture<64> trace;
  bn::test::FakeSink sink;
  bn::core::TraceStream stream{trace.tracer, sink};
  KeepingOwner owner;
  bn::test::FakeLight light;
  BookMenu menu{owner, stream};
};

// A clock that advances a little each time it is read.
class SteppingClock final : public bn::core::Clock {
 public:
  std::uint64_t NowUs() noexcept override {
    now += 10;
    return now;
  }
  std::uint64_t now = 0;
};

// A page 400 by 600 pixels to draw the menu in, with a margin of 10, in a
// face at size 20, plain and bold, whose lines are 24 pixels tall. A menu's
// rows are 36 apart, and the first row begins at 76.
struct Page {
  static constexpr std::uint16_t kMargin = 10;
  static constexpr std::uint16_t kWidth = 400;
  static constexpr std::uint16_t kHeight = 600;

  Page() {
    std::vector<bn::test::ImageFace> faces;
    for (const std::uint8_t style : {std::uint8_t{0}, bn::draw::kBold}) {
      bn::test::ImageFace face = bn::test::EmptyFace(0, style, 20);
      for (std::uint32_t letter = '!'; letter <= '~'; ++letter) {
        face.glyphs[letter] = bn::test::Block(40, 8, 12, 3);
      }
      face.glyphs[' '] = bn::test::Blank(20);
      faces.push_back(face);
    }
    image = bn::test::FontImageBytes(faces);
    EXPECT_EQ(fonts.Open(std::span<const std::uint8_t>(image)), bn::draw::FontStatus::kOk);
    bn::layout::ReadingChoices choices;
    choices.size = 20;
    choices.pageWidth = kWidth;
    choices.pageHeight = kHeight;
    choices.pageMargin = kMargin;
    EXPECT_TRUE(setting.Choose(choices));
    display.present = true;
    display.levels = 4;
    display.Resize({.width = kWidth, .height = kHeight});
    EXPECT_TRUE(panel.Start());
    panel.UseOwnPictures(own);
  }

  void Draw(BookMenu& menu) { menu.Draw(drawer, panel, own, kMargin); }

  // A point of the page, `x` across and `y` down in pixels, in thousandths
  // of the page, as a touch reports it: the least thousandths that come back
  // to that pixel.
  static std::uint16_t Across(std::int32_t x) { return static_cast<std::uint16_t>(((x * 1000) + kWidth - 1) / kWidth); }
  static std::uint16_t Down(std::int32_t y) { return static_cast<std::uint16_t>(((y * 1000) + kHeight - 1) / kHeight); }

  std::vector<std::uint8_t> image;
  bn::draw::FontImage fonts;
  bn::layout::FaceMeasure measure;
  bn::layout::FaceSetting setting{fonts, measure};
  SteppingClock clock;
  bn::test::FakeDisplay display;
  bn::hw::PlanePanel planes{display, clock};
  bn::reader::GlyphPanel panel{planes, clock, fonts};
  std::vector<std::uint8_t> own = std::vector<std::uint8_t>(16384);
  bn::reader::MenuDrawer drawer{setting, measure};
};

// A touch at `x` across and `y` down of the page, in pixels.
BookPress TouchAt(std::int32_t x, std::int32_t y) {
  return {.touch = true, .across = Page::Across(x), .down = Page::Down(y)};
}

TEST(BookMenu, ShowsInItsTopListWhatTheReaderChose) {
  Fixture fixture;
  fixture.owner.kind = FaceRole::kSans;
  fixture.owner.size = 36;
  fixture.owner.justification = Justification::kAsTheBook;
  fixture.owner.sleepScreen = SleepScreen::kBand;
  EXPECT_FALSE(fixture.menu.IsOpen());
  fixture.menu.Open();
  ASSERT_TRUE(fixture.menu.IsOpen());
  EXPECT_EQ(fixture.menu.ShownTitle(), "Menu");
  EXPECT_EQ(fixture.Labels(), (std::vector<std::string>{"Font: sans, 36 px", "Alignment: as in the book",
                                                        "Sleep screen: a band over the page", "Books"}));
  EXPECT_EQ(fixture.menu.TheMenu().Mark(), 0U);
}

TEST(BookMenu, HasLightInItsTopListOnlyOnADeviceWithALight) {
  Fixture fixture;
  fixture.light.level = bn::core::LightAt(40);
  fixture.menu.UseLight(&fixture.light);
  fixture.menu.Open();
  EXPECT_EQ(fixture.Labels(), (std::vector<std::string>{"Font: serif, 30 px", "Alignment: left",
                                                        "Sleep screen: the cover", "Light: 40", "Books"}));
  // The item after Light is Books, with or without the light.
  EXPECT_EQ(fixture.Select(4), Took::kChanged);
  EXPECT_EQ(fixture.menu.ShownTitle(), "Books");
  fixture.menu.UseLight(nullptr);
  fixture.menu.Open();
  EXPECT_EQ(fixture.menu.ShownCount(), 4U);
  EXPECT_EQ(fixture.Select(3), Took::kChanged);
  EXPECT_EQ(fixture.menu.ShownTitle(), "Books");
}

TEST(BookMenu, ListsTheSizesItsOwnerHasWithTheMarkOnTheOneInForce) {
  Fixture fixture;
  fixture.menu.Open();
  EXPECT_EQ(fixture.Select(0), Took::kChanged);
  EXPECT_EQ(fixture.menu.ShownTitle(), "Font");
  EXPECT_EQ(fixture.Labels(), (std::vector<std::string>{"Size: 30 px", "Typeface: serif"}));
  EXPECT_EQ(fixture.Select(0), Took::kChanged);
  EXPECT_EQ(fixture.menu.ShownTitle(), "Size");
  EXPECT_EQ(fixture.Labels(), (std::vector<std::string>{"24 px", "30 px", "36 px"}));
  EXPECT_EQ(fixture.menu.TheMenu().Mark(), 1U);
}

TEST(BookMenu, PassesAChosenSizeToItsOwnerAndGoesUpAList) {
  Fixture fixture;
  fixture.menu.Open();
  EXPECT_EQ(fixture.Select(0), Took::kChanged);
  EXPECT_EQ(fixture.Select(0), Took::kChanged);
  // From 30 px, the next item is 36 px.
  EXPECT_EQ(fixture.Select(1), Took::kChanged);
  EXPECT_EQ(fixture.owner.calls, std::vector<std::string>{"size 36"});
  EXPECT_EQ(fixture.menu.ShownTitle(), "Font");
  EXPECT_EQ(fixture.Labels(), (std::vector<std::string>{"Size: 36 px", "Typeface: serif"}));
}

TEST(BookMenu, PassesAChoiceToItsOwnerEvenWhenItIsTheOneInForce) {
  Fixture fixture;
  fixture.menu.Open();
  // Alignment, whose mark is on Left, the one in force.
  EXPECT_EQ(fixture.Select(1), Took::kChanged);
  EXPECT_EQ(fixture.menu.ShownTitle(), "Alignment");
  EXPECT_EQ(fixture.Labels(), (std::vector<std::string>{"Left", "As in the book", "Justified"}));
  EXPECT_EQ(fixture.Select(0), Took::kChanged);
  EXPECT_EQ(fixture.owner.calls, std::vector<std::string>{"justification ragged"});
  EXPECT_EQ(fixture.menu.ShownTitle(), "Menu");
  // Sleep screen: from the cover, two items on is a plain page.
  EXPECT_EQ(fixture.Select(1), Took::kChanged);
  EXPECT_EQ(fixture.menu.ShownTitle(), "Sleep screen");
  EXPECT_EQ(fixture.Labels(), (std::vector<std::string>{"The book's cover", "A band over the page", "A plain page"}));
  EXPECT_EQ(fixture.Select(2), Took::kChanged);
  EXPECT_EQ(fixture.owner.calls, (std::vector<std::string>{"justification ragged", "sleep screen a plain page"}));
  EXPECT_EQ(fixture.menu.ShownLabel(2), "Sleep screen: a plain page");
}

TEST(BookMenu, StaysOnTheTypefacesWhenItsOwnerCannotLayOutTextInTheOneChosen) {
  Fixture fixture;
  fixture.owner.hasSans = false;
  fixture.menu.Open();
  EXPECT_EQ(fixture.Select(0), Took::kChanged);
  EXPECT_EQ(fixture.Select(1), Took::kChanged);
  EXPECT_EQ(fixture.menu.ShownTitle(), "Typeface");
  EXPECT_EQ(fixture.Labels(), (std::vector<std::string>{"Serif", "Sans (not available)"}));
  EXPECT_EQ(fixture.Select(1), Took::kChanged);
  EXPECT_EQ(fixture.owner.calls, std::vector<std::string>{"kind sans"});
  EXPECT_EQ(fixture.menu.ShownTitle(), "Typeface");
  // The serif, which the owner has, goes up a list.
  EXPECT_EQ(fixture.Select(1), Took::kChanged);
  EXPECT_EQ(fixture.owner.calls, (std::vector<std::string>{"kind sans", "kind serif"}));
  EXPECT_EQ(fixture.menu.ShownTitle(), "Font");
}

TEST(BookMenu, NamesEachBookWithoutItsEndingAndClosesWhenOneIsChosen) {
  Fixture fixture;
  fixture.menu.Open();
  EXPECT_EQ(fixture.Select(3), Took::kChanged);
  EXPECT_EQ(fixture.menu.ShownTitle(), "Books");
  // A name no longer than the ending stays whole.
  EXPECT_EQ(fixture.Labels(), (std::vector<std::string>{"Emma", "Persuasion", "x"}));
  // The mark is on the open book.
  EXPECT_EQ(fixture.menu.TheMenu().Mark(), 1U);
  EXPECT_EQ(fixture.Select(1), Took::kClosed);
  EXPECT_FALSE(fixture.menu.IsOpen());
  EXPECT_EQ(fixture.owner.calls, std::vector<std::string>{"book 2"});
}

TEST(BookMenu, ClosesFromItsTopListAtBackAndFromAnyListAtMenu) {
  Fixture fixture;
  fixture.menu.Open();
  EXPECT_EQ(fixture.Select(0), Took::kChanged);
  EXPECT_EQ(fixture.Press(Action::kBack), Took::kChanged);
  EXPECT_EQ(fixture.menu.ShownTitle(), "Menu");
  EXPECT_EQ(fixture.Press(Action::kBack), Took::kClosed);
  fixture.menu.Open();
  EXPECT_EQ(fixture.Select(0), Took::kChanged);
  EXPECT_EQ(fixture.Press(Action::kMenu), Took::kClosed);
  EXPECT_TRUE(fixture.owner.calls.empty());
}

TEST(BookMenu, DoesNothingWithASwipeAndLogsIt) {
  Fixture fixture;
  fixture.menu.Open();
  EXPECT_EQ(
      fixture.menu.Take(BookPress{.action = Action::kMenu, .touch = true, .swipe = true, .across = 990, .down = 20}),
      Took::kNothing);
  EXPECT_TRUE(fixture.menu.IsOpen());
  EXPECT_EQ(fixture.Lines(), std::vector<std::string>{"book: a swipe down from 990/20 in the menu: nothing"});
}

TEST(BookMenu, LogsTheListItShows) {
  Fixture fixture;
  fixture.menu.Open();
  EXPECT_EQ(fixture.Press(Action::kNext), Took::kChanged);
  fixture.menu.LogShown();
  EXPECT_EQ(fixture.Lines(), std::vector<std::string>{"book: menu: Menu, 4 items, the mark on 2"});
}

TEST(BookMenu, ActsOnATapOnWhatItDrewOnceAFingerHasTouchedThePanel) {
  Fixture fixture;
  Page page;
  fixture.menu.Open();
  page.Draw(fixture.menu);
  // Without a touch, the title bar has no Back.
  EXPECT_FALSE(fixture.menu.Spots().back);
  fixture.menu.NoteTouch();
  page.Draw(fixture.menu);
  EXPECT_TRUE(fixture.menu.Spots().back);
  // The second row, Alignment.
  const std::int32_t secondRow = fixture.menu.Spots().rowsTop + fixture.menu.Spots().pitch + 4;
  EXPECT_EQ(fixture.menu.Take(TouchAt(200, secondRow)), Took::kChanged);
  EXPECT_EQ(fixture.menu.ShownTitle(), "Alignment");
  // The menu has not drawn that list yet, so a tap where its rows will be
  // lands on the list that the panel still shows, and does nothing.
  EXPECT_EQ(fixture.menu.Take(TouchAt(200, secondRow)), Took::kNothing);
  EXPECT_TRUE(fixture.owner.calls.empty());
  page.Draw(fixture.menu);
  EXPECT_EQ(fixture.menu.Take(TouchAt(200, secondRow)), Took::kChanged);
  EXPECT_EQ(fixture.owner.calls, std::vector<std::string>{"justification as in the book"});
  // Back, at the right of the title bar, closes the menu from the top list.
  page.Draw(fixture.menu);
  EXPECT_EQ(fixture.menu.Take(TouchAt(390, 12)), Took::kClosed);
  const std::vector<std::string> lines = fixture.Lines();
  ASSERT_EQ(lines.size(), 4U);
  EXPECT_EQ(lines[0].substr(0, 16), "book: a touch at");
  EXPECT_EQ(lines[0].substr(lines[0].find(" in the menu")), " in the menu: item 2");
  EXPECT_EQ(lines[3].substr(lines[3].find(" in the menu")), " in the menu: back");
}

TEST(BookMenu, LeavesItsScreenToDrawAChangeThatAPressReturns) {
  Fixture fixture;
  Page page;
  fixture.menu.Open();
  page.Draw(fixture.menu);
  EXPECT_FALSE(fixture.menu.Dirty());
  EXPECT_FALSE(fixture.menu.RedrawDue());
  EXPECT_FALSE(fixture.menu.LightTakesEvents());

  // Take() returns the change, and the screen draws the menu after it, so
  // the menu does not report the change again.
  EXPECT_EQ(fixture.Press(Action::kNext), Took::kChanged);
  EXPECT_FALSE(fixture.menu.Dirty());
  EXPECT_FALSE(fixture.menu.RedrawDue());
}

TEST(BookMenu, OpensTheLightsPageWhereTheLightIsAndStepsItAtEachPress) {
  Fixture fixture;
  fixture.light.level = bn::core::LightAt(50);
  fixture.menu.UseLight(&fixture.light);
  fixture.menu.Open();
  EXPECT_EQ(fixture.Select(3), Took::kChanged);
  ASSERT_TRUE(fixture.menu.LightOpen());
  EXPECT_EQ(fixture.menu.LightAt(), 50);
  fixture.menu.LogShown();
  // Previous, the upper button, raises the slider by 5.
  EXPECT_EQ(fixture.Press(Action::kPrevious), Took::kChanged);
  EXPECT_EQ(fixture.menu.LightAt(), 55);
  EXPECT_EQ(fixture.light.level, bn::core::LightAt(55));
  EXPECT_EQ(fixture.Press(Action::kNext), Took::kChanged);
  EXPECT_EQ(fixture.Press(Action::kNext), Took::kChanged);
  EXPECT_EQ(fixture.light.level, bn::core::LightAt(45));
  EXPECT_EQ(fixture.owner.calls, (std::vector<std::string>{"light 55", "light 50", "light 45"}));
  // Select has no other slider to go to.
  EXPECT_EQ(fixture.Press(Action::kSelect), Took::kNothing);
  // Back returns to the list, which shows where the light is.
  EXPECT_EQ(fixture.Press(Action::kBack), Took::kChanged);
  EXPECT_FALSE(fixture.menu.LightOpen());
  ASSERT_TRUE(fixture.menu.IsOpen());
  EXPECT_EQ(fixture.menu.ShownLabel(3), "Light: 45");
  EXPECT_EQ(fixture.Lines(),
            (std::vector<std::string>{"book: menu: Light, at 50", "book: light set to 55 by a button",
                                      "book: light set to 50 by a button", "book: light set to 45 by a button"}));
}

TEST(BookMenu, FollowsAFingerOnTheLightsSliderAndIsDueOnlyOnceTheFingerLifts) {
  Fixture fixture;
  Page page;
  fixture.light.level = bn::core::LightAt(50);
  fixture.menu.UseLight(&fixture.light);
  fixture.menu.Open();
  EXPECT_EQ(fixture.Select(3), Took::kChanged);
  page.Draw(fixture.menu);
  // The page takes events as they come only once the panel has shown it.
  EXPECT_FALSE(fixture.menu.LightTakesEvents());
  fixture.menu.PanelShowed();
  ASSERT_TRUE(fixture.menu.LightTakesEvents());
  const bn::reader::ControlSpots::Row row = fixture.menu.LightSpots().rows[0];
  const std::uint16_t down = Page::Down((row.top + row.bottom) / 2);
  // A finger lands past the end of the track, and slides to before its start.
  fixture.menu.TakeLight({.kind = bn::core::InputEventKind::kTouch, .across = Page::Across(row.to + 2), .down = down});
  EXPECT_EQ(fixture.menu.LightAt(), bn::core::kLightMost);
  EXPECT_EQ(fixture.light.level, bn::core::kLightWhole);
  EXPECT_FALSE(fixture.menu.RedrawDue());
  fixture.menu.TakeLight(
      {.kind = bn::core::InputEventKind::kTouchMove, .across = Page::Across(row.from - 2), .down = down});
  EXPECT_EQ(fixture.menu.LightAt(), 0);
  EXPECT_EQ(fixture.light.level, 0);
  EXPECT_FALSE(fixture.menu.RedrawDue());
  EXPECT_TRUE(fixture.owner.calls.empty());
  fixture.menu.TakeLight(
      {.kind = bn::core::InputEventKind::kTouchLift, .across = Page::Across(row.from - 2), .down = down});
  EXPECT_TRUE(fixture.menu.RedrawDue());
  EXPECT_EQ(fixture.owner.calls, std::vector<std::string>{"light 0"});
  EXPECT_EQ(fixture.Lines(), std::vector<std::string>{"book: light set to 0 by a finger"});
  // The page drawn again has Back, since a finger has touched the panel, and
  // a touch on it returns to the list.
  page.Draw(fixture.menu);
  EXPECT_FALSE(fixture.menu.RedrawDue());
  EXPECT_TRUE(fixture.menu.LightSpots().back);
  fixture.menu.TakeLight(
      {.kind = bn::core::InputEventKind::kTouch, .across = Page::Across(390), .down = Page::Down(12)});
  EXPECT_FALSE(fixture.menu.LightOpen());
  EXPECT_TRUE(fixture.menu.RedrawDue());
}

TEST(BookMenu, TakesATouchThatWaitedForTheLightsPageAsATap) {
  Fixture fixture;
  Page page;
  fixture.light.level = bn::core::LightAt(50);
  fixture.menu.UseLight(&fixture.light);
  fixture.menu.Open();
  EXPECT_EQ(fixture.Select(3), Took::kChanged);
  page.Draw(fixture.menu);
  const bn::reader::ControlSpots::Row row = fixture.menu.LightSpots().rows[0];
  // The finger has lifted since, so the tap sets the slider and lets it go.
  EXPECT_EQ(fixture.menu.Take(TouchAt(row.to + 2, (row.top + row.bottom) / 2)), Took::kChanged);
  EXPECT_EQ(fixture.menu.LightAt(), bn::core::kLightMost);
  EXPECT_EQ(fixture.owner.calls, std::vector<std::string>{"light 100"});
  EXPECT_EQ(fixture.Lines(), std::vector<std::string>{"book: light set to 100 by a finger"});
}

TEST(BookMenu, NamesABookAsItsFileIsNamedWithoutTheEnding) {
  EXPECT_EQ(BookMenu::BookLabel("Emma.epub"), "Emma");
  EXPECT_EQ(BookMenu::BookLabel("Emma.EPUB"), "Emma");
  EXPECT_EQ(BookMenu::BookLabel(".epub"), ".epub");
  EXPECT_STREQ(BookMenu::KindName(FaceRole::kSerif), "serif");
  EXPECT_STREQ(BookMenu::KindName(FaceRole::kSans), "sans");
}

}  // namespace
