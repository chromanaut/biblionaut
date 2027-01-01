#include "ui/menu_session.h"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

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

// A list of rows with one line. The menu stays open after each choice.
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
  std::optional<std::size_t> opens;  // The row of the first list that opens another list.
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
  // Returns a tap in the middle of row `row`, as the drawer last placed it.
  // Without such a row, the tap is at the top of the page.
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
  // The panel still shows the first page, which has no previous page.
  swipe.swipe = Swipe::kDown;
  EXPECT_EQ(at.session.Take(swipe), Menu::Result::kNothing);
  at.Draw();
  EXPECT_EQ(at.session.Take(swipe), Menu::Result::kMoved);
  EXPECT_EQ(at.session.TheMenu().Mark(), 0U);
  EXPECT_FALSE(at.rows.chosen);
}

TEST(MenuSession, TurnsPagesWithEveryButtonAndShowsNoMarkWithoutARowOfButtons) {
  Session at;
  at.session.UseButtonRow(false);
  at.rows.count = 100;
  at.Draw();
  const std::size_t second = at.session.TheMenu().ShownPage().after;
  ASSERT_GT(second, 1U);
  for (const auto& [forward, back] :
       {std::pair(Action::kNext, Action::kPrevious), std::pair(Action::kNextChapter, Action::kPreviousChapter)}) {
    EXPECT_EQ(at.session.Take({.action = forward}), Menu::Result::kMoved);
    EXPECT_EQ(at.session.TheMenu().Mark(), second);
    EXPECT_EQ(at.session.Take({.action = back}), Menu::Result::kMoved);
    EXPECT_EQ(at.session.TheMenu().Mark(), 0U);
  }
  EXPECT_FALSE(at.session.ListFrame().mark);
  // In a list that fits on one page, the buttons have no effect.
  at.rows.count = 3;
  at.Draw();
  for (const Action action : {Action::kNext, Action::kPrevious, Action::kNextChapter, Action::kPreviousChapter}) {
    EXPECT_EQ(at.session.Take({.action = action}), Menu::Result::kNothing);
    EXPECT_EQ(at.session.TheMenu().Mark(), 0U);
  }
  // With a row of buttons, Down moves the mark.
  at.session.UseButtonRow(true);
  EXPECT_TRUE(at.session.ListFrame().mark);
  EXPECT_EQ(at.session.Take({.action = Action::kNext}), Menu::Result::kMoved);
  EXPECT_EQ(at.session.TheMenu().Mark(), 1U);
}

TEST(MenuSession, ChangesTheTabOrTurnsPagesWithEveryButtonWithoutARowOfButtons) {
  Session at;
  at.session.UseButtonRow(false);
  at.session.UseTabs({.names = kTabs, .shown = 0});
  at.Draw();
  EXPECT_EQ(at.session.Take({.action = Action::kNext}), Menu::Result::kNothing);
  EXPECT_EQ(at.session.TakeTab(), 1U);
  EXPECT_EQ(at.session.Take({.action = Action::kPrevious}), Menu::Result::kNothing);
  EXPECT_EQ(at.session.TakeTab(), 2U);
  // A list of several pages wraps around without moving the mark to the tabs.
  at.rows.count = 100;
  at.Draw();
  EXPECT_EQ(at.session.Take({.action = Action::kPrevious}), Menu::Result::kMoved);
  EXPECT_FALSE(at.session.OnTabs());
  const std::size_t last = at.session.TheMenu().Mark();
  EXPECT_GT(last, 0U);
  EXPECT_EQ(at.session.Take({.action = Action::kNext}), Menu::Result::kMoved);
  EXPECT_EQ(at.session.TheMenu().Mark(), 0U);
  EXPECT_EQ(at.session.TakeTab(), std::nullopt);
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
  EXPECT_EQ(at.session.Take({.action = Action::kBack}), Menu::Result::kNothing);
  EXPECT_EQ(at.session.Take({.action = Action::kMenu}), Menu::Result::kNothing);
  EXPECT_TRUE(at.session.TheMenu().IsOpen());
  at.session.UseFrame({.back = true});
  EXPECT_EQ(at.session.Take({.action = Action::kBack}), Menu::Result::kClosed);
}

TEST(MenuSession, GoesFromTabToTabWithTheButtonsThatHaveNoPageToTurn) {
  Session at;
  at.session.UseButtonRow(true);
  at.session.UseTabs({.names = kTabs, .shown = 0});
  at.Draw();
  EXPECT_EQ(at.session.Take({.action = Action::kNextChapter}), Menu::Result::kNothing);
  EXPECT_EQ(at.session.TakeTab(), 1U);
  EXPECT_EQ(at.session.TakeTab(), std::nullopt) << "a press asks once";
  // The tabs wrap around.
  EXPECT_EQ(at.session.Take({.action = Action::kPreviousChapter}), Menu::Result::kNothing);
  EXPECT_EQ(at.session.TakeTab(), 2U);
  at.session.UseTabs({.names = kTabs, .shown = 2});
  static_cast<void>(at.session.Take({.action = Action::kNextChapter}));
  EXPECT_EQ(at.session.TakeTab(), 0U);
  // The mark wraps around the rows, and does not move to the tabs.
  EXPECT_EQ(at.session.Take({.action = Action::kPrevious}), Menu::Result::kMoved);
  EXPECT_FALSE(at.session.OnTabs());
  EXPECT_EQ(at.session.TheMenu().Mark(), 2U);
  EXPECT_EQ(at.session.Take({.action = Action::kNext}), Menu::Result::kMoved);
  EXPECT_FALSE(at.session.OnTabs());
  EXPECT_EQ(at.session.TheMenu().Mark(), 0U);
  EXPECT_FALSE(at.rows.chosen);

  // With a single tab, there is no other tab to request.
  at.session.UseTabs({.names = std::span(kTabs).first(1), .shown = 0});
  EXPECT_EQ(at.session.Take({.action = Action::kNextChapter}), Menu::Result::kNothing);
  EXPECT_EQ(at.session.TakeTab(), std::nullopt);
}

TEST(MenuSession, StopsOnTheTabsBetweenTheLastRowOfALongListAndTheFirst) {
  Session at;
  at.session.UseButtonRow(true);
  at.rows.count = 100;
  at.session.UseTabs({.names = kTabs, .shown = 1});
  at.Draw();
  const std::size_t second = at.session.TheMenu().ShownPage().after;
  ASSERT_GT(second, 0U);
  // While the mark is on a row, next chapter and previous chapter turn pages.
  EXPECT_EQ(at.session.Take({.action = Action::kNextChapter}), Menu::Result::kMoved);
  EXPECT_EQ(at.session.TheMenu().Mark(), second);
  EXPECT_EQ(at.session.Take({.action = Action::kPreviousChapter}), Menu::Result::kMoved);
  EXPECT_EQ(at.session.TheMenu().Mark(), 0U);
  EXPECT_EQ(at.session.TakeTab(), std::nullopt);

  // Previous moves the mark from the first row to the tabs.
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

  // Previous moves the mark from the tabs to the last row, and next moves it
  // back.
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
  // After ForgetDrawn(), the same tap has no effect.
  at.session.ForgetDrawn();
  EXPECT_EQ(tap(900), Menu::Result::kNothing);
  EXPECT_EQ(at.session.TakeTab(), std::nullopt);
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
  // The panel still shows the first list, but a tap on its tabs has no effect.
  EXPECT_EQ(at.session.Take(onTab), Menu::Result::kNothing);
  EXPECT_EQ(at.session.TakeTab(), std::nullopt);
  EXPECT_TRUE(at.session.ListFrame().title);
  EXPECT_TRUE(at.session.ListFrame().tabs.names.empty());
  at.Draw();
  EXPECT_TRUE(at.session.Spots().parts.Has(bn::ui::PartSpots::Part::kBack));
  EXPECT_FALSE(at.session.Spots().parts.Has(bn::ui::PartSpots::Part::kTab));
  // The buttons do not request a tab either.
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
  // The list has no row for the mark to move to.
  EXPECT_EQ(at.session.Take({.action = Action::kNext}), Menu::Result::kNothing);
  EXPECT_FALSE(at.session.OnTabs());
  // A swipe goes back only if the top list has a previous screen.
  const auto swipe = [&at](bool back) {
    at.session.UseFrame({.back = back});
    at.session.DrawNote(at.desk.drawer, {.title = "none", .text = "copy some", .action = "again"}, at.desk.panel, 8);
    return at.session.Take({.touch = true, .swipe = Swipe::kRight});
  };
  EXPECT_EQ(swipe(false), Menu::Result::kNothing);
  EXPECT_EQ(swipe(true), Menu::Result::kClosed);
}

}  // namespace
