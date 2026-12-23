#include "reader/menu_session.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

#include "core/byte_map.h"
#include "layout/reading_choices.h"
#include "reader/actions.h"
#include "reader/book_input.h"
#include "reader/desk.h"
#include "reader/menu.h"
#include "viewer_fixture.h"

namespace {

using bn::reader::Action;
using bn::reader::BookPress;
using bn::reader::Menu;
using bn::reader::MenuSession;
using bn::reader::Swipe;

// A list of rows of one line, which stays open whatever is chosen.
class Rows final : public bn::reader::MenuSource {
 public:
  std::string MenuTitle(std::uint16_t) const override { return "rows"; }
  std::size_t MenuCount(std::uint16_t) const override { return count; }
  bn::reader::MenuItem MenuItemAt(std::uint16_t, std::size_t) const override { return {}; }
  bn::reader::MenuText MenuTextAt(std::uint16_t, std::size_t) const override { return {.label = "row"}; }
  bn::reader::MenuAfter MenuChoose(std::uint16_t, std::size_t index) override {
    chosen = index;
    return bn::reader::MenuAfter::kStay;
  }

  std::size_t count = 3;
  std::optional<std::size_t> chosen;
};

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
  BookPress TapOn(std::size_t row) const {
    const auto& at = session.Spots().parts.rows[row];
    return {.touch = true,
            .across = 500,
            .down = static_cast<std::uint16_t>((at.top + at.bottom) * 500 / desk.panel.PageHeight())};
  }

  bn::test::viewer::Fixture device;
  bn::core::MemoryByteMap map{device.image};
  bn::reader::Desk desk{device.planes, device.clock, map};
  Rows rows;
  MenuSession session{rows};
};

TEST(MenuSession, ChoosesTheRowThatATapLandsOnOnlyWhileThePanelShowsTheList) {
  Session at;
  at.Draw();
  const BookPress tap = at.TapOn(1);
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
  BookPress swipe = at.TapOn(1);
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
  EXPECT_FALSE(at.session.Frame().touch);
  EXPECT_EQ(at.session.Take(at.TapOn(1)), Menu::Result::kChosen);
  EXPECT_TRUE(at.session.Frame().mark);

  EXPECT_TRUE(at.session.NoteTouch());
  EXPECT_FALSE(at.session.NoteTouch());
  EXPECT_FALSE(at.session.Frame().mark);
  EXPECT_TRUE(at.session.Frame().touch);
  // Right has no page to turn to, and still shows the mark, once.
  EXPECT_EQ(at.session.Take({.action = Action::kNextChapter}), Menu::Result::kMoved);
  EXPECT_TRUE(at.session.Frame().mark);
  EXPECT_TRUE(at.session.Frame().touch);
  EXPECT_EQ(at.session.Take({.action = Action::kNextChapter}), Menu::Result::kNothing);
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

}  // namespace
