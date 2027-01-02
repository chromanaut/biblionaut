#include "ui/control_menu.h"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/byte_map.h"
#include "core/input.h"
#include "desk_fixture.h"
#include "layout/reading_choices.h"
#include "ui/actions.h"
#include "ui/control_session.h"
#include "ui/controls.h"
#include "ui/desk.h"
#include "ui/glyph_panel.h"
#include "ui/menu.h"
#include "ui/menu_drawer.h"
#include "ui/part_spots.h"
#include "ui/screen_input.h"

namespace {

using bn::core::Button;
using bn::core::InputEvent;
using bn::core::InputEventKind;
using bn::ui::Action;
using bn::ui::Control;
using bn::ui::ControlMenu;
using bn::ui::ControlSession;
using bn::ui::Menu;
using bn::ui::MenuItem;
using bn::ui::MenuText;
using bn::ui::PartSpots;
using bn::ui::ScreenPress;
using bn::ui::Swipe;
using Placed = bn::ui::GlyphPanel::Placed;
using Result = bn::ui::ControlPage::Result;

// The numbers of two pages of controls. The list has an item for each of them,
// after a plain item.
constexpr std::uint16_t kPair = 3;    // A slider at 50 of 100, and an option with three choices.
constexpr std::uint16_t kSingle = 5;  // A slider at 20 of 100.
constexpr std::uint16_t kList = 0;
enum Item : std::uint8_t { kPlainItem, kPairItem, kSingleItem, kItems };

class Screen final : public bn::ui::ControlMenuSource {
 public:
  std::string MenuTitle(std::uint16_t) const override { return "list"; }
  std::size_t MenuCount(std::uint16_t) const override { return kItems; }
  MenuItem MenuItemAt(std::uint16_t, std::size_t) const override { return {}; }
  MenuText MenuTextAt(std::uint16_t, std::size_t index) const override {
    return {.label = std::array{"plain", "pair", "single"}[index]};
  }
  bn::ui::MenuAfter MenuChoose(std::uint16_t, std::size_t index) override {
    if (index == kPairItem) {
      menu->Page().Open(kPair, std::array{Control{.value = 50, .step = 5},
                                          Control{.value = 0, .most = 2, .kind = Control::Kind::kOption}});
    } else if (index == kSingleItem) {
      menu->Page().Open(kSingle, std::array{Control{.value = 20, .step = 5}});
    }
    return bn::ui::MenuAfter::kStay;
  }
  std::string PageTitle(std::uint16_t page) const override { return page == kPair ? "two" : "one"; }
  MenuText PageTextAt(std::uint16_t page, std::size_t row) const override {
    return {.label = (page == kPair ? "pair " : "single ") + std::to_string(row),
            .value = std::to_string(menu->Page().ValueAt(row))};
  }
  std::string_view PageLeave(std::uint16_t page) const override {
    return page == kPair ? "leave" : ControlMenuSource::PageLeave(page);
  }
  void PageDid(std::uint16_t page, const ControlSession::Done& done) override {
    did.push_back({.page = page, .result = done.result, .row = done.row, .settled = done.settled});
  }

  struct Did {
    std::uint16_t page = 0;
    Result result = Result::kNothing;
    std::size_t row = 0;
    bool settled = false;
    bool operator==(const Did&) const = default;
  };
  ControlMenu* menu = nullptr;
  std::vector<Did> did;
};
using Did = Screen::Did;

struct Fixture {
  Fixture() {
    EXPECT_TRUE(desk.Start(device.stream, "menu"));
    bn::layout::ReadingChoices choices;
    choices.pageWidth = desk.panel.PageWidth();
    choices.pageHeight = desk.panel.PageHeight();
    EXPECT_TRUE(desk.setting.Choose(choices));
    screen.menu = &menu;
    menu.Open(kList);
  }
  Menu::Result Press(Action action) { return menu.Take({.action = action}); }
  // Draws the menu, and returns what Draw() returns: whether this is another
  // list or page than before.
  bool DrawsAnother(const bn::ui::TextSample& sample = {}) {
    return menu.Draw(desk.drawer, desk.panel, kMargin, sample);
  }
  void Draw(const bn::ui::TextSample& sample = {}) { static_cast<void>(DrawsAnother(sample)); }
  // Draws the menu, and reports that the panel has shown it.
  void Show() {
    Draw();
    menu.PanelShowed();
  }
  // Chooses item `index` of the list, and shows the page that it opens.
  void OpenPage(Item index) {
    menu.Lists().TheMenu().MarkAt(index);
    EXPECT_EQ(Press(Action::kSelect), Menu::Result::kChosen);
    EXPECT_TRUE(menu.PageOpen());
    Show();
  }
  // Returns the title, and then each row's label and value.
  std::vector<std::string> Says() const {
    std::vector<std::string> says = {menu.Title()};
    for (std::size_t row = 0; row < menu.Count(); ++row) {
      const MenuText text = menu.TextAt(row);
      says.push_back(text.label + (text.value.empty() ? "" : " " + text.value));
    }
    return says;
  }
  std::vector<Placed> Drawn() const { return {desk.panel.Glyphs().begin(), desk.panel.Glyphs().end()}; }
  // Returns a finger's event on the page's first slider, at the value 0 or at
  // its maximum.
  InputEvent OnSlider(InputEventKind kind, bool most) const {
    const PartSpots::Row& at = menu.Page().Spots().rows[0];
    return {.kind = kind,
            .across = Thousandths(most ? at.to : at.from, desk.panel.PageWidth()),
            .down = Thousandths((at.top + at.bottom) / 2, desk.panel.PageHeight())};
  }
  // Returns a tap in the middle of row `row` of the list that was drawn last.
  ScreenPress TapOn(std::size_t row) const {
    const PartSpots::Row& at = menu.Lists().Spots().parts.rows[row];
    return {.touch = true, .across = 500, .down = Thousandths((at.top + at.bottom) / 2, desk.panel.PageHeight())};
  }
  static std::uint16_t Thousandths(std::int32_t pixel, std::int32_t size) {
    return static_cast<std::uint16_t>(((pixel * 1000) + size - 1) / size);
  }

  static constexpr std::uint16_t kMargin = 8;
  bn::test::DeskFixture device;
  bn::core::MemoryByteMap map{device.image};
  bn::ui::Desk desk{device.planes, device.clock, map};
  Screen screen;
  ControlMenu menu{screen};
};

constexpr InputEvent kRight = {.button = Button::kRight, .kind = InputEventKind::kPress};

TEST(ControlMenu, ShowsThePageThatAnItemOpensInPlaceOfItsListAndReturnsToTheListAtBack) {
  Fixture at;
  at.menu.Lists().UseButtonRow(true);
  const std::vector<std::string> list = {"list", "plain", "pair", "single"};
  EXPECT_FALSE(at.menu.PageOpen());
  EXPECT_EQ(at.Says(), list);
  EXPECT_EQ(at.Press(Action::kNext), Menu::Result::kMoved);
  EXPECT_EQ(at.menu.Mark(), 1U);
  EXPECT_TRUE(at.screen.did.empty()) << "no page is open";

  EXPECT_EQ(at.Press(Action::kSelect), Menu::Result::kChosen);
  EXPECT_TRUE(at.menu.PageOpen());
  EXPECT_EQ(at.Says(), (std::vector<std::string>{"two", "pair 0 50", "pair 1 0"}));
  EXPECT_EQ(at.menu.Mark(), 0U) << "the mark of the page";
  EXPECT_EQ(at.Press(Action::kNext), Menu::Result::kMoved);
  EXPECT_EQ(at.menu.Mark(), 1U);

  EXPECT_EQ(at.Press(Action::kBack), Menu::Result::kLeft);
  EXPECT_TRUE(at.menu.IsOpen());
  EXPECT_FALSE(at.menu.PageOpen());
  EXPECT_EQ(at.Says(), list);
  EXPECT_EQ(at.menu.Mark(), 1U) << "the mark of the list, on the item of the page";
  EXPECT_EQ(at.Press(Action::kBack), Menu::Result::kClosed);
  EXPECT_FALSE(at.menu.IsOpen());
}

TEST(ControlMenu, TellsItsScreenWhatAPressDidAndOnWhichPage) {
  Fixture at;
  at.OpenPage(kPairItem);
  EXPECT_EQ(at.Press(Action::kNextChapter), Menu::Result::kMoved);
  EXPECT_EQ(at.screen.did, (std::vector<Did>{{kPair, Result::kChanged, 0, true}}));
  EXPECT_EQ(at.menu.Page().ValueAt(0), 55);
  // PageDid() still receives the number of the page that this press closes.
  EXPECT_EQ(at.Press(Action::kBack), Menu::Result::kLeft);
  ASSERT_EQ(at.screen.did.size(), 2U);
  EXPECT_EQ(at.screen.did[1].page, kPair);
  EXPECT_EQ(at.screen.did[1].result, Result::kLeft);

  at.OpenPage(kSingleItem);
  EXPECT_EQ(at.Press(Action::kPreviousChapter), Menu::Result::kMoved);
  EXPECT_EQ(at.screen.did.back(), (Did{kSingle, Result::kChanged, 0, true}));
  // The slider is at its end.
  at.menu.Page().Controls()[0].value = 0;
  EXPECT_EQ(at.Press(Action::kPreviousChapter), Menu::Result::kNothing);
}

TEST(ControlMenu, TakesEventsAsTheyComeOnlyOnceThePanelHasShownAPageOfControls) {
  Fixture at;
  at.Show();
  EXPECT_FALSE(at.menu.TakesEvents()) << "a list";
  at.menu.TakeEvent(kRight);
  EXPECT_TRUE(at.screen.did.empty()) << "no page takes it";
  EXPECT_FALSE(at.menu.Changed());

  at.menu.Lists().TheMenu().MarkAt(kSingleItem);
  EXPECT_EQ(at.Press(Action::kSelect), Menu::Result::kChosen);
  EXPECT_FALSE(at.menu.TakesEvents()) << "the panel shows the list still";
  at.Show();
  EXPECT_TRUE(at.menu.TakesEvents());
  at.menu.TakeEvent(kRight);
  EXPECT_EQ(at.screen.did, (std::vector<Did>{{kSingle, Result::kChanged, 0, true}}));
  at.menu.TakeEvent({.button = Button::kBack, .kind = InputEventKind::kPress});
  EXPECT_FALSE(at.menu.TakesEvents());
  EXPECT_TRUE(at.menu.RedrawDue()) << "the list, in place of the page";
}

TEST(ControlMenu, IsDueToBeDrawnForAnEventOnlyOnceNoFingerHoldsASlider) {
  Fixture at;
  at.OpenPage(kPairItem);
  EXPECT_FALSE(at.menu.RedrawDue());
  at.menu.TakeEvent(kRight);
  EXPECT_TRUE(at.menu.Changed());
  EXPECT_TRUE(at.menu.RedrawDue());
  // A finger lands before the screen has drawn that change.
  at.menu.TakeEvent(at.OnSlider(InputEventKind::kTouch, true));
  EXPECT_EQ(at.menu.Page().ValueAt(0), 100);
  EXPECT_TRUE(at.menu.Changed());
  EXPECT_FALSE(at.menu.RedrawDue());
  at.menu.TakeEvent(at.OnSlider(InputEventKind::kTouchLift, true));
  EXPECT_TRUE(at.menu.RedrawDue());
  at.Show();
  EXPECT_FALSE(at.menu.Changed());
  EXPECT_FALSE(at.menu.RedrawDue());
}

TEST(ControlMenu, CountsAChangeThatItsScreenNotesAndLeavesThoseOfAPressToIt) {
  Fixture at;
  at.OpenPage(kPairItem);
  EXPECT_EQ(at.Press(Action::kNextChapter), Menu::Result::kMoved);
  EXPECT_FALSE(at.menu.Changed());
  at.menu.NoteChange();
  EXPECT_TRUE(at.menu.Changed());
  EXPECT_TRUE(at.menu.RedrawDue());
  at.Draw();
  EXPECT_FALSE(at.menu.Changed());
}

TEST(ControlMenu, ClosesItsPageWithItselfAndOpensAtItsListAgain) {
  Fixture at;
  at.OpenPage(kPairItem);
  at.menu.Close();
  EXPECT_FALSE(at.menu.IsOpen());
  EXPECT_FALSE(at.menu.PageOpen());
  EXPECT_FALSE(at.menu.TakesEvents());
  at.menu.Open(kList);
  at.OpenPage(kPairItem);
  // Open() also closes a page that is still open.
  at.menu.Open(kList);
  EXPECT_FALSE(at.menu.PageOpen());
  EXPECT_EQ(at.menu.Title(), "list");
}

TEST(ControlMenu, ActsOnATapOnlyOnceTheListIsDrawn) {
  Fixture at;
  at.Show();
  const ScreenPress tap = at.TapOn(kPairItem);
  at.menu.Open(kList);
  EXPECT_EQ(at.menu.Take(tap), Menu::Result::kNothing);
  EXPECT_FALSE(at.menu.PageOpen());
  at.Show();
  EXPECT_EQ(at.menu.Take(tap), Menu::Result::kChosen);
  EXPECT_TRUE(at.menu.Page().Shows(kPair));
}

TEST(ControlMenu, TellsWhetherItDrewAnotherListOrPageThanBefore) {
  Fixture at;
  EXPECT_TRUE(at.DrawsAnother()) << "the first";
  EXPECT_FALSE(at.DrawsAnother());
  at.menu.Lists().TheMenu().MarkAt(kPairItem);
  EXPECT_EQ(at.Press(Action::kSelect), Menu::Result::kChosen);
  EXPECT_TRUE(at.DrawsAnother()) << "the page that the item opens";
  EXPECT_EQ(at.Press(Action::kNextChapter), Menu::Result::kMoved);
  EXPECT_FALSE(at.DrawsAnother()) << "its slider moved";
  EXPECT_EQ(at.Press(Action::kBack), Menu::Result::kLeft);
  EXPECT_TRUE(at.DrawsAnother()) << "the list again";
  // Open another page without drawing the list in between.
  at.OpenPage(kPairItem);
  EXPECT_EQ(at.Press(Action::kBack), Menu::Result::kLeft);
  at.menu.Lists().TheMenu().MarkAt(kSingleItem);
  EXPECT_EQ(at.Press(Action::kSelect), Menu::Result::kChosen);
  EXPECT_TRUE(at.DrawsAnother());
  // Open the menu again, and then the same page.
  at.menu.Open(kList);
  at.menu.Lists().TheMenu().MarkAt(kSingleItem);
  EXPECT_EQ(at.Press(Action::kSelect), Menu::Result::kChosen);
  EXPECT_TRUE(at.DrawsAnother());
}

TEST(ControlMenu, OffersTheGesturesOfWhatItShows) {
  Fixture at;
  at.Show();
  EXPECT_TRUE(at.menu.Gestures().list);
  EXPECT_TRUE(at.menu.Gestures().leftEdge);
  at.OpenPage(kPairItem);
  EXPECT_FALSE(at.menu.Gestures().list) << "a finger may drag a slider";
  EXPECT_TRUE(at.menu.Gestures().leftEdge);
  EXPECT_EQ(at.menu.Take({.touch = true, .swipe = Swipe::kUp}), Menu::Result::kNothing);
  EXPECT_EQ(at.menu.Take({.touch = true, .swipe = Swipe::kRight}), Menu::Result::kLeft);
  EXPECT_FALSE(at.menu.PageOpen());
  at.menu.Close();
  EXPECT_FALSE(at.menu.Gestures().list);
  EXPECT_FALSE(at.menu.Gestures().leftEdge) << "it is closed";
}

TEST(ControlMenu, DrawsAPageWithItsScreensWordsAndTheSampleItIsGiven) {
  Fixture at;
  at.menu.Lists().UseButtonRow(true);
  at.Draw();
  const std::vector<Placed> list = at.Drawn();
  at.OpenPage(kPairItem);
  const std::vector<Placed> page = at.Drawn();
  const std::array rows = {MenuText{.label = "pair 0", .value = "50"}, MenuText{.label = "pair 1", .value = "0"}};
  // Returns what ControlSession draws for the same words.
  const auto drawn = [&at](const ControlSession::Words& words) {
    at.menu.Page().Draw(at.desk.drawer, at.desk.panel, Fixture::kMargin, words);
    return at.Drawn();
  };
  EXPECT_EQ(page, drawn({.title = "two", .rows = rows, .leave = "leave"}));
  EXPECT_NE(page, drawn({.title = "two", .rows = rows})) << "the hint over Back";

  const bn::ui::TextSample sample = {.text = "some words to read"};
  at.Draw(sample);
  const std::vector<Placed> sampled = at.Drawn();
  EXPECT_NE(sampled, page);
  EXPECT_EQ(sampled, drawn({.title = "two", .rows = rows, .leave = "leave", .sample = sample}));

  // A list ignores the sample.
  EXPECT_EQ(at.Press(Action::kBack), Menu::Result::kLeft);
  at.menu.Lists().TheMenu().MarkAt(0);
  at.Draw(sample);
  EXPECT_EQ(at.Drawn(), list);
  at.OpenPage(kSingleItem);
  const std::array single = {MenuText{.label = "single 0", .value = "20"}};
  EXPECT_EQ(at.Drawn(), drawn({.title = "one", .rows = single})) << "Back, where the screen names nothing else";
}

}  // namespace
