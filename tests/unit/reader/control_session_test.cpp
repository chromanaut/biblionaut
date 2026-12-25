#include "reader/control_session.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "core/byte_map.h"
#include "core/input.h"
#include "layout/reading_choices.h"
#include "reader/actions.h"
#include "reader/controls.h"
#include "reader/desk.h"
#include "reader/glyph_panel.h"
#include "reader/menu.h"
#include "reader/menu_session.h"
#include "reader/part_spots.h"
#include "viewer_fixture.h"

namespace {

using bn::core::Button;
using bn::core::InputEvent;
using bn::core::InputEventKind;
using bn::reader::Action;
using bn::reader::Control;
using bn::reader::ControlPage;
using bn::reader::ControlSession;
using bn::reader::MenuSession;
using bn::reader::MenuText;
using bn::reader::PartSpots;
using bn::reader::Swipe;
using Result = ControlPage::Result;

constexpr std::uint16_t kPage = 7;

// The list that the page takes the place of, which these tests never show.
class NoList final : public bn::reader::MenuSource {
 public:
  std::string MenuTitle(std::uint16_t) const override { return {}; }
  std::size_t MenuCount(std::uint16_t) const override { return 0; }
  bn::reader::MenuItem MenuItemAt(std::uint16_t, std::size_t) const override { return {}; }
  MenuText MenuTextAt(std::uint16_t, std::size_t) const override { return {}; }
  bn::reader::MenuAfter MenuChoose(std::uint16_t, std::size_t) override { return bn::reader::MenuAfter::kStay; }
};

// A page of two sliders at 50 of 100, and an option of three choices, or of as
// many of those as Open() is given.
struct Session {
  Session() {
    EXPECT_TRUE(desk.Start(device.stream, "controls"));
    bn::layout::ReadingChoices choices;
    choices.pageWidth = desk.panel.PageWidth();
    choices.pageHeight = desk.panel.PageHeight();
    EXPECT_TRUE(desk.setting.Choose(choices));
  }
  void Open(std::size_t count = 3) {
    const std::array<Control, 3> all = {Control{.value = 50, .step = 5}, Control{.value = 50, .step = 5},
                                        Control{.value = 0, .most = 2, .kind = Control::Kind::kOption}};
    controls.Open(kPage, std::span(all).first(count));
  }
  // Draws the page, and has the panel show it.
  void Show() {
    const std::array<MenuText, 3> rows = {MenuText{.label = "one"}, MenuText{.label = "two"},
                                          MenuText{.label = "three"}};
    controls.Draw(desk.drawer, desk.panel, 8,
                  {.title = "controls", .rows = std::span(rows).first(controls.Controls().size())});
    controls.PanelShowed();
  }
  std::vector<std::uint16_t> Values() const {
    std::vector<std::uint16_t> values;
    for (const Control& control : controls.Controls()) {
      values.push_back(control.value);
    }
    return values;
  }
  // An event of a finger on the row `row`, at `x` across in pixels.
  InputEvent Finger(InputEventKind kind, std::size_t row, std::int32_t x) const {
    const PartSpots::Row& at = controls.Spots().rows[row];
    const auto thousandths = [](std::int32_t pixel, std::int32_t size) {
      return static_cast<std::uint16_t>(((pixel * 1000) + size - 1) / size);
    };
    return {.kind = kind,
            .across = thousandths(x, desk.panel.PageWidth()),
            .down = thousandths((at.top + at.bottom) / 2, desk.panel.PageHeight())};
  }
  static InputEvent PressOf(Button button) { return {.button = button, .kind = InputEventKind::kPress}; }

  bn::test::viewer::Fixture device;
  bn::core::MemoryByteMap map{device.image};
  bn::reader::Desk desk{device.planes, device.clock, map};
  NoList list;
  MenuSession menu{list};
  ControlSession controls{menu};
};

TEST(ControlSession, ShowsThePageItOpensAndTakesEventsOnceThePanelHasShownIt) {
  Session at;
  EXPECT_FALSE(at.controls.IsOpen());
  at.controls.PanelShowed();  // The list, which is not the page.
  EXPECT_FALSE(at.controls.TakesEvents());
  at.Open();
  EXPECT_TRUE(at.controls.Shows(kPage));
  EXPECT_FALSE(at.controls.Shows(kPage + 1));
  EXPECT_FALSE(at.controls.TakesEvents());
  EXPECT_EQ(at.Values(), (std::vector<std::uint16_t>{50, 50, 0}));
  EXPECT_EQ(at.controls.ValueAt(0), 50);
  EXPECT_EQ(at.controls.ValueAt(3), 0) << "the page has no such control";
  at.Show();
  EXPECT_TRUE(at.controls.TakesEvents());

  at.controls.Close();
  EXPECT_FALSE(at.controls.TakesEvents());
  EXPECT_FALSE(at.controls.Shows(kPage));
  EXPECT_FALSE(at.controls.Shows(0)) << "no page is open";
  // Opened again, it waits for the panel again, with its controls as given.
  at.Open(1);
  EXPECT_FALSE(at.controls.TakesEvents());
  EXPECT_EQ(at.Values(), std::vector<std::uint16_t>{50});
}

TEST(ControlSession, ForgetsAChangeThatWasNotDueWhenThePageClosed) {
  Session at;
  at.Open();
  at.Show();
  const InputEvent touch = at.Finger(InputEventKind::kTouch, 0, at.controls.Spots().rows[0].to);
  EXPECT_FALSE(at.controls.TakeEvent(touch).redraw);
  at.controls.Close();
  EXPECT_FALSE(at.controls.Held()) << "no page is open";
  at.Open();
  at.Show();
  EXPECT_FALSE(at.controls.TakeEvent({.button = Button::kRight, .kind = InputEventKind::kRelease}).redraw);
}

TEST(ControlSession, KeepsAPageOfMoreControlsThanItHasRoomForToThoseItHas) {
  Session at;
  std::array<Control, ControlSession::kMostControls + 2> many{};
  at.controls.Open(kPage, many);
  EXPECT_EQ(at.controls.Controls().size(), ControlSession::kMostControls);
}

TEST(ControlSession, SelectMarksTheNextControlWhereThereIsARowOfButtonsAndElseChangesTheMarkedOne) {
  Session at;
  at.menu.UseButtonRow(true);
  at.Open();
  EXPECT_EQ(at.controls.Take({.action = Action::kSelect}).result, Result::kMarked);
  EXPECT_EQ(at.controls.Mark(), 1U);
  at.menu.UseButtonRow(false);
  at.Open();
  const auto done = at.controls.Take({.action = Action::kSelect});
  EXPECT_EQ(done.result, Result::kChanged);
  EXPECT_EQ(done.row, 0U);
  EXPECT_TRUE(done.settled);
  EXPECT_FALSE(done.byFinger);
  EXPECT_TRUE(done.redraw);
  EXPECT_EQ(at.controls.ValueAt(0), 55);
}

TEST(ControlSession, IsDueToBeDrawnOnlyOnceTheFingerLetsTheSliderGo) {
  Session at;
  at.Open();
  at.Show();
  const PartSpots::Row row = at.controls.Spots().rows[1];
  auto done = at.controls.TakeEvent(at.Finger(InputEventKind::kTouch, 1, row.from));
  EXPECT_EQ(done.result, Result::kChanged);
  EXPECT_EQ(done.row, 1U);
  EXPECT_TRUE(done.byFinger);
  EXPECT_FALSE(done.settled);
  EXPECT_FALSE(done.redraw);
  EXPECT_TRUE(at.controls.Held());
  EXPECT_EQ(at.controls.ValueAt(1), 0);

  done = at.controls.TakeEvent(at.Finger(InputEventKind::kTouchMove, 1, row.to));
  EXPECT_FALSE(done.settled);
  EXPECT_FALSE(done.redraw);
  EXPECT_EQ(at.controls.ValueAt(1), 100);

  // The lift changes nothing, and still settles the slider.
  done = at.controls.TakeEvent(at.Finger(InputEventKind::kTouchLift, 1, row.to));
  EXPECT_EQ(done.result, Result::kNothing);
  EXPECT_EQ(done.row, 1U);
  EXPECT_TRUE(done.settled);
  EXPECT_TRUE(done.redraw);
  EXPECT_FALSE(at.controls.Held());
  // Once: the change was reported.
  at.Show();
  done = at.controls.TakeEvent(at.Finger(InputEventKind::kTouchLift, 1, row.to));
  EXPECT_FALSE(done.settled);
  EXPECT_FALSE(done.redraw);
}

TEST(ControlSession, NamesTheSliderThatAFingerHoldsWhereAButtonMarksAnother) {
  Session at;
  at.Open();
  at.Show();
  const PartSpots::Row row = at.controls.Spots().rows[1];
  static_cast<void>(at.controls.TakeEvent(at.Finger(InputEventKind::kTouch, 1, row.from)));
  auto done = at.controls.TakeEvent(Session::PressOf(Button::kDown));
  EXPECT_EQ(done.result, Result::kMarked);
  EXPECT_FALSE(done.settled);
  EXPECT_FALSE(done.redraw) << "a finger holds a slider";
  EXPECT_EQ(at.controls.Mark(), 2U);
  done = at.controls.TakeEvent(at.Finger(InputEventKind::kTouchMove, 1, row.to));
  EXPECT_EQ(done.result, Result::kChanged);
  EXPECT_EQ(done.row, 1U);
  done = at.controls.TakeEvent(at.Finger(InputEventKind::kTouchLift, 1, row.to));
  EXPECT_EQ(done.row, 1U);
  EXPECT_TRUE(done.settled);
  EXPECT_TRUE(done.redraw);
  EXPECT_EQ(at.Values(), (std::vector<std::uint16_t>{50, 100, 0}));
}

TEST(ControlSession, SettlesWhatAButtonChangesWhileAFingerHoldsAnotherSlider) {
  Session at;
  at.Open();
  at.Show();
  const PartSpots::Row row = at.controls.Spots().rows[1];
  static_cast<void>(at.controls.TakeEvent(at.Finger(InputEventKind::kTouch, 1, row.from)));
  static_cast<void>(at.controls.TakeEvent(Session::PressOf(Button::kDown)));
  auto done = at.controls.TakeEvent(Session::PressOf(Button::kRight));
  EXPECT_EQ(done.result, Result::kChanged);
  EXPECT_EQ(done.row, 2U);
  EXPECT_FALSE(done.byFinger);
  EXPECT_TRUE(done.settled);
  EXPECT_FALSE(done.redraw);
  EXPECT_EQ(at.Values(), (std::vector<std::uint16_t>{50, 0, 1}));
  // The finger's lift was lost, and it lands on the first slider.
  done = at.controls.TakeEvent(at.Finger(InputEventKind::kTouch, 0, row.to));
  EXPECT_EQ(done.row, 0U);
  EXPECT_FALSE(done.settled);
  EXPECT_EQ(at.Values(), (std::vector<std::uint16_t>{100, 0, 1}));
}

TEST(ControlSession, LiftsATouchThatWaitedWhereItLanded) {
  Session at;
  at.menu.UseFrame({.mark = false});
  at.Open();
  at.Show();
  const InputEvent touch = at.Finger(InputEventKind::kTouch, 0, at.controls.Spots().rows[0].to);
  auto done = at.controls.Take({.touch = true, .across = touch.across, .down = touch.down});
  EXPECT_EQ(done.result, Result::kChanged);
  EXPECT_TRUE(done.byFinger);
  EXPECT_TRUE(done.settled);
  EXPECT_TRUE(done.redraw);
  EXPECT_FALSE(at.controls.Held());
  EXPECT_EQ(at.controls.ValueAt(0), 100);
  // Again at the same place, it changes nothing, and is where the reader left
  // the slider all the same.
  done = at.controls.Take({.touch = true, .across = touch.across, .down = touch.down});
  EXPECT_EQ(done.result, Result::kNothing);
  EXPECT_TRUE(done.settled);
  EXPECT_FALSE(done.redraw);
  EXPECT_FALSE(at.menu.Frame().mark) << "only a button shows the mark";
}

TEST(ControlSession, LeavesThePageAtBackAndAtASwipeOnlyWhereBackIsDrawn) {
  Session at;
  at.Open();
  at.Show();
  EXPECT_FALSE(at.controls.Gestures().leftEdge);
  EXPECT_FALSE(at.controls.Take({.touch = true, .swipe = Swipe::kRight}).redraw);
  EXPECT_TRUE(at.controls.IsOpen());
  auto done = at.controls.Take({.action = Action::kBack});
  EXPECT_EQ(done.result, Result::kLeft);
  EXPECT_TRUE(done.redraw);
  EXPECT_FALSE(at.controls.IsOpen());

  // The first touch brings Back, although it lands on nothing.
  at.Open();
  at.Show();
  EXPECT_TRUE(at.controls.TakeEvent({.kind = InputEventKind::kTouch, .across = 500, .down = 1000}).redraw);
  at.Show();
  EXPECT_TRUE(at.controls.Gestures().leftEdge);
  for (const Swipe other : {Swipe::kUp, Swipe::kDown}) {
    EXPECT_FALSE(at.controls.Take({.touch = true, .swipe = other, .across = 500, .down = 500}).redraw);
    EXPECT_TRUE(at.controls.IsOpen());
  }
  EXPECT_EQ(at.Values(), (std::vector<std::uint16_t>{50, 50, 0}));
  done = at.controls.Take({.touch = true, .swipe = Swipe::kRight});
  EXPECT_EQ(done.result, Result::kLeft);
  EXPECT_TRUE(done.redraw);
  EXPECT_FALSE(at.controls.IsOpen());

  // And so does a touch on Back, as it comes.
  at.Open();
  at.Show();
  done = at.controls.TakeEvent({.kind = InputEventKind::kTouch, .across = 990, .down = 10});
  EXPECT_EQ(done.result, Result::kLeft);
  EXPECT_TRUE(done.redraw);
  EXPECT_FALSE(at.controls.IsOpen());
}

TEST(ControlSession, IsDrawnAgainForTheMarkOnlyOnAPageThatHasOne) {
  Session at;
  for (const std::size_t count : {std::size_t{1}, std::size_t{3}}) {
    at.menu.UseFrame({});
    at.Open(count);
    at.Show();
    EXPECT_TRUE(at.controls.TakeEvent({.kind = InputEventKind::kTouch, .across = 500, .down = 1000}).redraw)
        << "the first touch brings Back";
    EXPECT_FALSE(at.menu.Frame().mark);
    // The slider is at its end, so that Right only shows the mark.
    at.controls.Controls()[0].value = 100;
    EXPECT_EQ(at.controls.TakeEvent(Session::PressOf(Button::kRight)).redraw, count > 1);
    EXPECT_TRUE(at.menu.Frame().mark);
    EXPECT_FALSE(at.controls.TakeEvent(Session::PressOf(Button::kRight)).redraw);
    // A touch hides it again. The page has had Back since the first.
    EXPECT_EQ(at.controls.TakeEvent({.kind = InputEventKind::kTouch, .across = 500, .down = 1000}).redraw, count > 1);
    // A press that waited shows it as well.
    EXPECT_EQ(at.controls.Take({.action = Action::kNextChapter}).redraw, count > 1);
    EXPECT_FALSE(at.controls.Take({.action = Action::kNextChapter}).redraw);
  }
}

TEST(ControlSession, HasNoMarkAndNoHintToMoveItOnAPageOfOneControl) {
  Session at;
  at.menu.UseButtonRow(true);
  // The letters in the lowest line of the page.
  const auto letters = [&at] {
    std::int32_t lowest = 0;
    for (const auto& placed : at.desk.panel.Glyphs()) {
      if (placed.kind == bn::reader::GlyphPanel::Placed::Kind::kGlyph) {
        lowest = std::max<std::int32_t>(lowest, placed.y);
      }
    }
    return std::ranges::count_if(at.desk.panel.Glyphs(), [lowest](const auto& placed) {
      return placed.kind == bn::reader::GlyphPanel::Placed::Kind::kGlyph && placed.y > lowest - 8;
    });
  };
  at.Open(2);
  at.Show();
  const auto both = letters();
  at.Open(1);
  at.Show();
  EXPECT_EQ(both - letters(), 4) << "Next";
  EXPECT_TRUE(at.menu.Frame().mark) << "the list keeps its mark";
  // With the list's mark hidden, the page is the same.
  const std::vector<bn::reader::GlyphPanel::Placed> shown(at.desk.panel.Glyphs().begin(), at.desk.panel.Glyphs().end());
  at.menu.UseFrame({.hints = true, .mark = false});
  at.Show();
  EXPECT_TRUE(std::ranges::equal(at.desk.panel.Glyphs(), shown));
}

TEST(ControlSession, DrawsTheSecondLineOfARowAndWhatBackDoes) {
  Session at;
  at.menu.UseButtonRow(true);
  at.Open(1);
  at.Show();
  const auto letters = [&at] {
    return std::ranges::count_if(at.desk.panel.Glyphs(), [](const auto& placed) {
      return placed.kind == bn::reader::GlyphPanel::Placed::Kind::kGlyph;
    });
  };
  const auto plain = letters();
  std::array<MenuText, 1> rows = {MenuText{.label = "one", .second = "under"}};
  at.controls.Draw(at.desk.drawer, at.desk.panel, 8, {.title = "controls", .rows = rows});
  EXPECT_EQ(letters() - plain, 5);
  rows[0].second.clear();
  at.controls.Draw(at.desk.drawer, at.desk.panel, 8, {.title = "controls", .rows = rows, .leave = "return"});
  EXPECT_EQ(letters() - plain, 2) << "return, in place of Back";
}

}  // namespace
