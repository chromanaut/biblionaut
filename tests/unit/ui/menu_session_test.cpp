#include "ui/menu_session.h"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "core/byte_map.h"
#include "desk_fixture.h"
#include "layout/reading_choices.h"
#include "ui/actions.h"
#include "ui/desk.h"
#include "ui/menu.h"
#include "ui/part_spots.h"
#include "ui/screen_input.h"

namespace {

using bn::ui::Action;
using bn::ui::Menu;
using bn::ui::MenuSession;
using bn::ui::ScreenPress;
using bn::ui::Swipe;

// A list of rows of one line, which stays open whatever is chosen.
class Rows final : public bn::ui::MenuSource {
 public:
  std::string MenuTitle(std::uint16_t) const override { return "rows"; }
  std::size_t MenuCount(std::uint16_t) const override { return count; }
  bn::ui::MenuItem MenuItemAt(std::uint16_t list, std::size_t index) const override {
    return list == 0 && index == opens ? bn::ui::MenuItem{.kind = bn::ui::MenuItem::Kind::kList, .list = 1}
                                       : bn::ui::MenuItem{};
  }
  bn::ui::MenuText MenuTextAt(std::uint16_t, std::size_t) const override { return {.label = "row"}; }
  bn::ui::MenuAfter MenuChoose(std::uint16_t, std::size_t index) override {
    chosen = index;
    return bn::ui::MenuAfter::kStay;
  }

  std::size_t count = 3;
  std::optional<std::size_t> opens;  // The row of the first list that opens another.
  std::optional<std::size_t> chosen;
};

constexpr std::array<std::string_view, 3> kTabs = {"One", "Two", "Three"};

struct Session {
  Session() {
    EXPECT_TRUE(desk.Start(device.stream, "rows"));
    bn::layout::ReadingChoices choices;
    choices.pageWidth = desk.panel.PageWidth();
    choices.pageHeight = desk.panel.PageHeight();
    EXPECT_TRUE(desk.setting.Choose(choices));
    session.TheMenu().Open(0);
  }
  void Draw() { session.Draw(desk.drawer, desk.panel, 8); }
  // A tap in the middle of the row `row` of those drawn, or where that row
  // would be if none is.
  ScreenPress TapOn(std::size_t row) const {
    const auto& at = session.Spots().parts.rows[row];
    return {.touch = true,
            .across = 500,
            .down = static_cast<std::uint16_t>((at.top + at.bottom) * 500 / desk.panel.PageHeight())};
  }

  bn::test::DeskFixture device;
  bn::core::MemoryByteMap map{device.image};
  bn::ui::Desk desk{device.planes, device.clock, map};
  Rows rows;
  MenuSession session{rows};
};

TEST(MenuSession, ChoosesTheRowThatATapLandsOnOnlyWhileThePanelShowsTheList) {
  Session at;
  at.Draw();
  const ScreenPress tap = at.TapOn(1);
  EXPECT_EQ(at.session.Take(tap), Menu::Result::kChosen);
  EXPECT_EQ(at.rows.chosen, 1U);
  EXPECT_EQ(at.session.TheMenu().Mark(), 1U);

  at.rows.chosen.reset();
  at.session.ForgetDrawn();
  EXPECT_EQ(at.session.Take(tap), Menu::Result::kNothing);
  EXPECT_FALSE(at.rows.chosen);
  at.Draw();
  EXPECT_EQ(at.session.Take(tap), Menu::Result::kChosen);
  EXPECT_EQ(at.rows.chosen, 1U);
}

TEST(MenuSession, TurnsAPageAtASwipeAndChoosesNothing) {
  Session at;
  at.rows.count = 100;
  at.Draw();
  EXPECT_TRUE(at.session.Gestures().paged);
  const std::size_t rows = at.session.Spots().parts.count;
  ScreenPress swipe = at.TapOn(1);
  swipe.swipe = Swipe::kUp;
  EXPECT_EQ(at.session.Take(swipe), Menu::Result::kMoved);
  EXPECT_EQ(at.session.TheMenu().Mark(), rows);
  // The panel still shows the first page, which has none before it.
  swipe.swipe = Swipe::kDown;
  EXPECT_EQ(at.session.Take(swipe), Menu::Result::kNothing);
  at.Draw();
  EXPECT_EQ(at.session.Take(swipe), Menu::Result::kMoved);
  EXPECT_EQ(at.session.TheMenu().Mark(), 0U);
  EXPECT_FALSE(at.rows.chosen);
}

TEST(MenuSession, ShowsTheMarkAtAPressAndLeavesItToItsScreenToHideItAtATouch) {
  Session at;
  at.Draw();
  EXPECT_TRUE(at.session.Frame().mark);
  EXPECT_EQ(at.session.Take(at.TapOn(1)), Menu::Result::kChosen);
  EXPECT_TRUE(at.session.Frame().mark);

  EXPECT_TRUE(at.session.NoteTouch());
  EXPECT_FALSE(at.session.NoteTouch());
  EXPECT_FALSE(at.session.Frame().mark);
  // Right has no page to turn to, and still shows the mark, once.
  EXPECT_EQ(at.session.Take({.action = Action::kNextChapter}), Menu::Result::kMoved);
  EXPECT_TRUE(at.session.Frame().mark);
  EXPECT_EQ(at.session.Take({.action = Action::kNextChapter}), Menu::Result::kNothing);
}

TEST(MenuSession, DrawsForAFingerBeforeTheFirstTouchOnADeviceWithoutARowOfButtons) {
  using Part = bn::ui::PartSpots::Part;
  for (const bool buttons : {false, true}) {
    SCOPED_TRACE(buttons);
    Session at;
    at.rows.count = 100;
    at.session.UseButtonRow(buttons);
    at.Draw();
    EXPECT_EQ(at.session.Frame().mark, buttons);
    EXPECT_EQ(at.session.Spots().parts.Has(Part::kBack), !buttons);
    EXPECT_EQ(at.session.Spots().parts.Has(Part::kLater), !buttons);
  }
}

TEST(MenuSession, StaysOpenAtBackWhereThereIsNoScreenToGoBackTo) {
  Session at;
  at.session.UseFrame({.mark = false, .back = false});
  EXPECT_EQ(at.session.Take({.action = Action::kBack}), Menu::Result::kMoved) << "the mark shows";
  EXPECT_EQ(at.session.Take({.action = Action::kBack}), Menu::Result::kNothing);
  EXPECT_EQ(at.session.Take({.action = Action::kMenu}), Menu::Result::kNothing);
  EXPECT_TRUE(at.session.TheMenu().IsOpen());
  at.session.UseFrame({.back = true});
  EXPECT_EQ(at.session.Take({.action = Action::kBack}), Menu::Result::kClosed);
}

TEST(MenuSession, GoesFromTabToTabWithTheButtonsThatHaveNoPageToTurn) {
  Session at;
  at.session.UseTabs({.names = kTabs, .shown = 0});
  at.Draw();
  EXPECT_EQ(at.session.Take({.action = Action::kNextChapter}), Menu::Result::kNothing);
  EXPECT_EQ(at.session.TakeTab(), 1U);
  EXPECT_EQ(at.session.TakeTab(), std::nullopt) << "a press asks once";
  // Around the ends.
  EXPECT_EQ(at.session.Take({.action = Action::kPreviousChapter}), Menu::Result::kNothing);
  EXPECT_EQ(at.session.TakeTab(), 2U);
  at.session.UseTabs({.names = kTabs, .shown = 2});
  static_cast<void>(at.session.Take({.action = Action::kNextChapter}));
  EXPECT_EQ(at.session.TakeTab(), 0U);
  // The mark stays on the rows, and goes around them.
  EXPECT_EQ(at.session.Take({.action = Action::kPrevious}), Menu::Result::kMoved);
  EXPECT_FALSE(at.session.OnTabs());
  EXPECT_EQ(at.session.TheMenu().Mark(), 2U);
  EXPECT_EQ(at.session.Take({.action = Action::kNext}), Menu::Result::kMoved);
  EXPECT_FALSE(at.session.OnTabs());
  EXPECT_EQ(at.session.TheMenu().Mark(), 0U);
  EXPECT_FALSE(at.rows.chosen);

  // A tab alone has none to go to.
  at.session.UseTabs({.names = std::span(kTabs).first(1), .shown = 0});
  EXPECT_EQ(at.session.Take({.action = Action::kNextChapter}), Menu::Result::kNothing);
  EXPECT_EQ(at.session.TakeTab(), std::nullopt);
}

TEST(MenuSession, StopsOnTheTabsBetweenTheLastRowOfALongListAndTheFirst) {
  Session at;
  at.rows.count = 100;
  at.session.UseTabs({.names = kTabs, .shown = 1});
  at.Draw();
  const std::size_t second = at.session.TheMenu().ShownPage().after;
  ASSERT_GT(second, 0U);
  // The buttons that turn pages do so while the mark is on a row.
  EXPECT_EQ(at.session.Take({.action = Action::kNextChapter}), Menu::Result::kMoved);
  EXPECT_EQ(at.session.TheMenu().Mark(), second);
  EXPECT_EQ(at.session.Take({.action = Action::kPreviousChapter}), Menu::Result::kMoved);
  EXPECT_EQ(at.session.TheMenu().Mark(), 0U);
  EXPECT_EQ(at.session.TakeTab(), std::nullopt);

  // Up from the first row to the tabs, whose page is the first.
  EXPECT_EQ(at.session.Take({.action = Action::kPrevious}), Menu::Result::kMoved);
  EXPECT_TRUE(at.session.OnTabs());
  EXPECT_TRUE(at.session.ListFrame().tabs.marked);
  EXPECT_EQ(at.session.TheMenu().ShownPage().number, 0U);
  at.Draw();
  EXPECT_EQ(at.session.Take({.action = Action::kSelect}), Menu::Result::kNothing) << "it is the tab shown";
  EXPECT_FALSE(at.rows.chosen);
  EXPECT_EQ(at.session.Take({.action = Action::kNextChapter}), Menu::Result::kNothing);
  EXPECT_EQ(at.session.TakeTab(), 2U);
  EXPECT_EQ(at.session.Take({.action = Action::kPreviousChapter}), Menu::Result::kNothing);
  EXPECT_EQ(at.session.TakeTab(), 0U);

  // On to the last row, and back through the tabs to the first.
  EXPECT_EQ(at.session.Take({.action = Action::kPrevious}), Menu::Result::kMoved);
  EXPECT_FALSE(at.session.OnTabs());
  EXPECT_EQ(at.session.TheMenu().Mark(), 99U);
  EXPECT_EQ(at.session.Take({.action = Action::kNext}), Menu::Result::kMoved);
  EXPECT_TRUE(at.session.OnTabs());
  EXPECT_EQ(at.session.Take({.action = Action::kNext}), Menu::Result::kMoved);
  EXPECT_FALSE(at.session.OnTabs());
  EXPECT_EQ(at.session.TheMenu().Mark(), 0U);
}

TEST(MenuSession, AsksForTheTabThatATapIsOnUnlessItIsTheOneShown) {
  Session at;
  at.session.UseTabs({.names = kTabs, .shown = 1});
  at.Draw();
  EXPECT_FALSE(at.session.Spots().parts.Has(bn::ui::PartSpots::Part::kBack));
  const auto tap = [&at](std::uint16_t across) {
    return at.session.Take({.touch = true, .across = across, .down = 5});
  };
  EXPECT_EQ(tap(900), Menu::Result::kNothing);
  EXPECT_EQ(at.session.TakeTab(), 2U);
  EXPECT_EQ(tap(500), Menu::Result::kNothing);
  EXPECT_EQ(at.session.TakeTab(), std::nullopt);
  // Not once the panel shows something else.
  at.session.ForgetDrawn();
  EXPECT_EQ(tap(900), Menu::Result::kNothing);
  EXPECT_EQ(at.session.TakeTab(), std::nullopt);
}

TEST(MenuSession, TakesTheMarkOffTheTabsAtATouch) {
  Session at;
  at.rows.count = 100;
  at.session.UseTabs({.names = kTabs});
  at.Draw();
  EXPECT_EQ(at.session.Take({.action = Action::kPrevious}), Menu::Result::kMoved);
  ASSERT_TRUE(at.session.OnTabs());
  EXPECT_TRUE(at.session.NoteTouch());
  EXPECT_FALSE(at.session.OnTabs());
  // The next press shows the mark again, on the first row: here with its page turned.
  EXPECT_EQ(at.session.Take({.action = Action::kNextChapter}), Menu::Result::kMoved);
  EXPECT_EQ(at.session.TakeTab(), std::nullopt);
  EXPECT_GT(at.session.TheMenu().Mark(), 0U);
}

TEST(MenuSession, HasTabsOnlyOverTheFirstListAndATitleBarOverTheOthers) {
  Session at;
  at.rows.opens = 1;
  at.session.UseFrame({.mark = false, .back = true});
  at.session.UseTabs({.names = kTabs, .shown = 0});
  at.Draw();
  EXPECT_FALSE(at.session.ListFrame().title);
  EXPECT_EQ(at.session.ListFrame().tabs.names.size(), kTabs.size());
  const ScreenPress onTab{.touch = true, .across = 900, .down = 5};
  EXPECT_EQ(at.session.Take(at.TapOn(1)), Menu::Result::kEntered);
  // The panel still shows the first list, whose tabs do nothing now.
  EXPECT_EQ(at.session.Take(onTab), Menu::Result::kNothing);
  EXPECT_EQ(at.session.TakeTab(), std::nullopt);
  EXPECT_TRUE(at.session.ListFrame().title);
  EXPECT_TRUE(at.session.ListFrame().tabs.names.empty());
  at.Draw();
  EXPECT_TRUE(at.session.Spots().parts.Has(bn::ui::PartSpots::Part::kBack));
  EXPECT_FALSE(at.session.Spots().parts.Has(bn::ui::PartSpots::Part::kTab));
  // Nor do the buttons go to a tab.
  EXPECT_EQ(at.session.Take({.action = Action::kNextChapter}), Menu::Result::kMoved) << "the mark shows";
  EXPECT_EQ(at.session.Take({.action = Action::kNextChapter}), Menu::Result::kNothing);
  EXPECT_EQ(at.session.TakeTab(), std::nullopt);
  EXPECT_EQ(at.session.Take({.action = Action::kBack}), Menu::Result::kLeft);
  EXPECT_FALSE(at.session.ListFrame().title);
}

TEST(MenuSession, ShowsANoteUnderTheTabsInPlaceOfAListWithoutRows) {
  Session at;
  at.rows.count = 0;
  at.session.UseTabs({.names = kTabs, .shown = 0});
  at.session.DrawNote(at.desk.drawer, {.title = "none", .text = "copy some", .action = "again"}, at.desk.panel, 8);
  EXPECT_EQ(at.session.TapOf(at.TapOn(0)).kind, bn::ui::MenuTap::Kind::kItem);
  EXPECT_EQ(at.session.Take(at.TapOn(0)), Menu::Result::kNothing) << "its screen acts on it";
  EXPECT_EQ(at.session.Take({.touch = true, .across = 500, .down = 5}), Menu::Result::kNothing);
  EXPECT_EQ(at.session.TakeTab(), 1U);
  EXPECT_EQ(at.session.Take({.action = Action::kPreviousChapter}), Menu::Result::kNothing);
  EXPECT_EQ(at.session.TakeTab(), 2U);
  // There is no row to go to.
  EXPECT_EQ(at.session.Take({.action = Action::kNext}), Menu::Result::kNothing);
  EXPECT_FALSE(at.session.OnTabs());
  // A swipe goes back only where the screen has somewhere to go.
  const auto swipe = [&at](bool back) {
    at.session.UseFrame({.back = back});
    at.session.DrawNote(at.desk.drawer, {.title = "none", .text = "copy some", .action = "again"}, at.desk.panel, 8);
    return at.session.Take({.touch = true, .swipe = Swipe::kRight});
  };
  EXPECT_EQ(swipe(false), Menu::Result::kNothing);
  EXPECT_EQ(swipe(true), Menu::Result::kClosed);
}

}  // namespace
