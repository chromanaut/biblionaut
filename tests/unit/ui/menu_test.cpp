#include "ui/menu.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "ui/actions.h"

namespace {

using bn::ui::Action;
using bn::ui::Menu;
using bn::ui::MenuAfter;
using bn::ui::MenuItem;
using bn::ui::MenuRoom;
using bn::ui::MenuTap;
using bn::ui::MenuText;
using Result = bn::ui::Menu::Result;

// A screen with nested lists. The top list opens a list of fonts, which opens a
// list of sizes and a list of typefaces. The source records the label of each
// item that a test chooses.
class FakeSource final : public bn::ui::MenuSource {
 public:
  enum : std::uint8_t { kTop, kFont, kSize, kTypeface, kEmpty, kDeep, kProse };

  struct Entry {
    std::string label;
    MenuItem item;
  };

  FakeSource() {
    lists[kTop] = {{"Font", {.kind = MenuItem::Kind::kList, .list = kFont}},
                   {"Nothing in it", {.kind = MenuItem::Kind::kList, .list = kEmpty}},
                   {"Screenshot", {.kind = MenuItem::Kind::kAction}},
                   {"Deeper", {.kind = MenuItem::Kind::kList, .list = kDeep}}};
    lists[kFont] = {{"Size", {.kind = MenuItem::Kind::kList, .list = kSize}},
                    {"Typeface", {.kind = MenuItem::Kind::kList, .list = kTypeface}}};
    for (int size = 20; size <= 40; size += 5) {
      lists[kSize].push_back({std::to_string(size), {.kind = MenuItem::Kind::kOption, .current = size == 30}});
    }
    lists[kTypeface] = {{"Serif", {.kind = MenuItem::Kind::kOption, .current = true}},
                        {"Sans", {.kind = MenuItem::Kind::kOption}}};
    // Each item of this list opens the same list again.
    lists[kDeep] = {{"Again", {.kind = MenuItem::Kind::kList, .list = kDeep}},
                    {"Again too", {.kind = MenuItem::Kind::kList, .list = kDeep}}};
  }

  // Sets the number of lines in the list of prose.
  void WriteProse(std::size_t count) { lists[kProse].assign(count, {"a line", {.kind = MenuItem::Kind::kText}}); }

  std::string MenuTitle(std::uint16_t list) const override { return "list " + std::to_string(list); }
  std::size_t MenuCount(std::uint16_t list) const override { return lists[list].size(); }
  MenuText MenuTextAt(std::uint16_t list, std::size_t index) const override {
    return {.label = lists[list][index].label};
  }
  bool MenuSingleLine(std::uint16_t) const override { return singleLine; }
  bool MenuAllSecond(std::uint16_t) const override { return allSecond; }
  bool MenuRepeatsHeadings(std::uint16_t) const override { return repeatsHeadings; }
  bool MenuProse(std::uint16_t list) const override { return list == kProse; }
  MenuItem MenuItemAt(std::uint16_t list, std::size_t index) const override {
    ++itemsRead;
    return lists[list][index].item;
  }
  MenuAfter MenuChoose(std::uint16_t list, std::size_t index) override {
    chosen.push_back(lists[list][index].label);
    if (list == kSize || list == kTypeface) {
      for (std::size_t at = 0; at < lists[list].size(); ++at) {
        lists[list][at].item.current = at == index;
      }
      return MenuAfter::kUp;
    }
    return after;
  }
  MenuAfter MenuChooseDetail(std::uint16_t list) override {
    chosen.push_back("the detail of " + MenuTitle(list));
    return after;
  }

  MenuAfter MenuToggle(std::uint16_t list, std::size_t index) override {
    toggled.push_back(lists[list][index].label);
    return after;
  }

  std::vector<std::string> toggled;
  bool singleLine = false;
  bool allSecond = false;
  bool repeatsHeadings = false;
  mutable std::size_t itemsRead = 0;
  std::vector<Entry> lists[7];
  std::vector<std::string> chosen;
  MenuAfter after = MenuAfter::kClose;
};

// Returns the tap that MenuDrawer::Spots::At() would return for this part of
// the list that `menu` shows.
MenuTap TapOn(const Menu& menu, MenuTap::Kind kind, std::size_t index = 0) {
  MenuTap tap;
  tap.kind = kind;
  tap.index = index;
  if (menu.IsOpen()) {
    tap.list = menu.List();
    tap.depth = menu.Depth();
  }
  return tap;
}

TEST(Menu, OpensAtTheFirstItemOfItsTopList) {
  FakeSource source;
  Menu menu(source);
  EXPECT_FALSE(menu.IsOpen());
  menu.Open(FakeSource::kTop);
  EXPECT_TRUE(menu.IsOpen());
  EXPECT_EQ(menu.List(), FakeSource::kTop);
  EXPECT_EQ(menu.Depth(), 1U);
  EXPECT_EQ(menu.Mark(), 0U);
}

TEST(Menu, SingleLinePagesMatchMeasuredPagesWithoutReadingItems) {
  FakeSource source;
  Menu menu(source);
  menu.Open(FakeSource::kSize);
  for (const MenuRoom room : {MenuRoom{.whole = 50, .footed = 20, .row = 10, .most = 5},
                              MenuRoom{.whole = 49, .footed = 20, .row = 10, .most = 5},
                              MenuRoom{.whole = 90, .footed = 60, .row = 10, .most = 3},
                              MenuRoom{.whole = 69, .footed = 42, .row = 10, .least = 14, .most = 5},
                              MenuRoom{.whole = 5, .footed = -5, .row = 10, .most = 4}}) {
    for (std::size_t mark = 0; mark < 5; ++mark) {
      menu.MarkAt(mark);
      source.singleLine = false;
      const Menu::Page measured = menu.PageIn(room);
      source.singleLine = true;
      source.itemsRead = 0;
      const Menu::Page page = menu.PageIn(room);
      EXPECT_EQ(source.itemsRead, 0U);
      EXPECT_EQ(page.first, measured.first);
      EXPECT_EQ(page.count, measured.count);
      EXPECT_EQ(page.pages, measured.pages);
      EXPECT_EQ(page.number, measured.number);
      EXPECT_EQ(page.before, measured.before);
      EXPECT_EQ(page.after, measured.after);
    }
  }
}

TEST(Menu, PagesOfRowsWithSecondLinesMatchMeasuredPagesWithoutReadingItems) {
  FakeSource source;
  for (auto& entry : source.lists[FakeSource::kSize]) {
    entry.item.second = true;
  }
  Menu menu(source);
  menu.Open(FakeSource::kSize);
  for (const MenuRoom room : {MenuRoom{.whole = 80, .footed = 50, .row = 10, .second = 6, .most = 5},
                              MenuRoom{.whole = 79, .footed = 47, .row = 10, .second = 6, .most = 5},
                              MenuRoom{.whole = 79, .footed = 47, .row = 10, .second = 6, .least = 14, .most = 5},
                              MenuRoom{.whole = 99, .footed = 60, .row = 10, .second = 6, .least = 20, .most = 5},
                              MenuRoom{.whole = 15, .footed = 5, .row = 10, .second = 6, .most = 5}}) {
    for (std::size_t mark = 0; mark < 5; ++mark) {
      menu.MarkAt(mark);
      source.allSecond = false;
      const Menu::Page measured = menu.PageIn(room);
      source.allSecond = true;
      source.itemsRead = 0;
      const Menu::Page page = menu.PageIn(room);
      EXPECT_EQ(source.itemsRead, 0U);
      EXPECT_EQ(page.first, measured.first);
      EXPECT_EQ(page.count, measured.count);
      EXPECT_EQ(page.pages, measured.pages);
      EXPECT_EQ(page.number, measured.number);
    }
  }
}

TEST(Menu, MakesARowThatAFingerChoosesAtLeastAsHighAsTheRoomAsksForAndAFigureAsLowAsItsText) {
  const MenuRoom room{.row = 10, .second = 6, .bar = 3, .least = 17};
  EXPECT_EQ(room.RowHeight({}), 17);
  EXPECT_EQ(room.RowHeight({.second = true}), 17);
  EXPECT_EQ(room.RowHeight({.second = true, .third = true}), 22);
  EXPECT_EQ(room.RowHeight({.second = true, .bar = true}), 19);
  EXPECT_EQ(room.RowHeight({.figure = true}), 10);
  EXPECT_EQ(room.RowHeight({.bar = true, .figure = true}), 13);
  EXPECT_EQ(room.RowHeight({.tall = true}), 34) << "as high as two of the others";
  EXPECT_EQ(MenuRoom{.row = 10}.RowHeight({.tall = true}), 10) << "without the height for a finger";
}

TEST(Menu, FitsMoreFiguresThanRowsToChooseOnAPage) {
  FakeSource source;
  Menu menu(source);
  menu.Open(FakeSource::kSize);
  ASSERT_EQ(source.lists[FakeSource::kSize].size(), 5U);
  // Five rows that show a figure need 50 pixels. Five other rows need 85.
  const MenuRoom room{.whole = 60, .footed = 45, .row = 10, .least = 17, .most = 9};
  EXPECT_EQ(menu.PageIn(room).count, 2U);
  EXPECT_EQ(menu.PageIn(room).pages, 3U);
  for (auto& entry : source.lists[FakeSource::kSize]) {
    entry.item.figure = true;
  }
  EXPECT_EQ(menu.PageIn(room).count, 5U);
  EXPECT_EQ(menu.PageIn(room).pages, 1U);
}

// A page with room for 13 lines of prose without a foot, 10 lines with a foot,
// or 3 rows.
constexpr MenuRoom kProseRoom = {.whole = 100, .footed = 80, .row = 30, .most = 3, .line = 7, .proseSpace = 4};

TEST(Menu, GivesAPageOfProseAsManyLinesAsFitUnderItsSpace) {
  FakeSource source;
  Menu menu(source);
  menu.Open(FakeSource::kProse);
  // All lines fit on one page without a foot.
  source.WriteProse(13);
  Menu::Page page = menu.PageIn(kProseRoom);
  EXPECT_EQ(page.pages, 1U);
  EXPECT_EQ(page.count, 13U);
  // The pages have a foot. MenuRoom::most does not limit the lines.
  source.WriteProse(14);
  page = menu.PageIn(kProseRoom);
  EXPECT_EQ(page.pages, 2U);
  EXPECT_EQ(page.first, 0U);
  EXPECT_EQ(page.count, 10U);
  EXPECT_EQ(page.after, 10U);
  EXPECT_EQ(page.before, 10U);
  source.WriteProse(95);
  menu.MarkAt(94);
  page = menu.PageIn(kProseRoom);
  EXPECT_EQ(page.pages, 10U);
  EXPECT_EQ(page.number, 9U);
  EXPECT_EQ(page.first, 90U);
  EXPECT_EQ(page.count, 5U);
  EXPECT_EQ(page.before, 80U);
  EXPECT_EQ(page.after, 0U);
  EXPECT_EQ(source.itemsRead, 0U);
  // A page that is too short for a line still has one line.
  page = menu.PageIn({.whole = 9, .footed = 5, .row = 30, .most = 3, .line = 7, .proseSpace = 4});
  EXPECT_EQ(page.pages, 95U);
  EXPECT_EQ(page.count, 1U);
  // Before the screen breaks its text, the list has no lines and one empty
  // page.
  source.WriteProse(0);
  page = menu.PageIn(kProseRoom);
  EXPECT_EQ(page.pages, 1U);
  EXPECT_EQ(page.count, 0U);
}

TEST(Menu, TurnsThePagesOfProseWithEveryActionThatMovesAndChoosesNothingInIt) {
  FakeSource source;
  source.WriteProse(25);
  Menu menu(source);
  menu.Open(FakeSource::kProse);
  menu.UseRoom(kProseRoom);
  const auto first = [&menu] { return menu.ShownPage().first; };
  EXPECT_EQ(menu.Act(Action::kNext), Result::kMoved);
  EXPECT_EQ(first(), 10U);
  EXPECT_EQ(menu.Act(Action::kNextChapter), Result::kMoved);
  EXPECT_EQ(first(), 20U);
  // The pages wrap around.
  EXPECT_EQ(menu.Act(Action::kNext), Result::kMoved);
  EXPECT_EQ(first(), 0U);
  EXPECT_EQ(menu.Act(Action::kPrevious), Result::kMoved);
  EXPECT_EQ(first(), 20U);
  EXPECT_EQ(menu.Act(Action::kPreviousChapter), Result::kMoved);
  EXPECT_EQ(first(), 10U);
  EXPECT_EQ(menu.Act(Action::kSelect), Result::kNothing);
  EXPECT_EQ(first(), 10U);
  EXPECT_TRUE(source.chosen.empty());
  EXPECT_EQ(menu.Tap(TapOn(menu, MenuTap::Kind::kItem, 12)), Result::kNothing);
  EXPECT_EQ(menu.Tap(TapOn(menu, MenuTap::Kind::kLater, menu.ShownPage().after)), Result::kMoved);
  EXPECT_EQ(first(), 20U);

  // A text on one page has no other page.
  source.WriteProse(13);
  EXPECT_EQ(menu.Act(Action::kNext), Result::kNothing);
  EXPECT_EQ(menu.Act(Action::kPrevious), Result::kNothing);
  EXPECT_EQ(first(), 0U);
  EXPECT_EQ(menu.Act(Action::kBack), Result::kClosed);
}

TEST(Menu, KeepsAHeadingOnThePageOfTheRowUnderIt) {
  FakeSource source;
  auto& items = source.lists[FakeSource::kSize];
  items[0].item.heading = true;
  items[2].item.heading = true;
  Menu menu(source);
  menu.Open(FakeSource::kSize);
  // Two headings and five rows are 64 pixels high.
  menu.MarkAt(0);
  EXPECT_EQ(menu.PageIn({.whole = 64, .footed = 40, .row = 10, .heading = 7, .most = 9}).pages, 1U);
  // The first page has room for a heading, two rows, and the second heading,
  // but not for the row under the second heading. The heading therefore moves
  // to the next page with its row.
  const MenuRoom room{.whole = 63, .footed = 43, .row = 10, .heading = 7, .most = 9};
  const Menu::Page first = menu.PageIn(room);
  EXPECT_EQ(first.count, 2U);
  EXPECT_EQ(first.pages, 2U);
  EXPECT_EQ(first.after, 2U);
  menu.MarkAt(4);
  const Menu::Page last = menu.PageIn(room);
  EXPECT_EQ(last.first, 2U);
  EXPECT_EQ(last.count, 3U);
  // With one more pixel, the row fits under its heading.
  menu.MarkAt(0);
  EXPECT_EQ(menu.PageIn({.whole = 63, .footed = 44, .row = 10, .heading = 7, .most = 9}).count, 3U);
}

// Returns the pages into which `menu` divides its list. Each string has the
// page's first item, the number of its items, and, after a colon, the item
// whose heading the page repeats. Also checks Page::before and Page::after.
std::vector<std::string> PagesOf(Menu& menu, const MenuRoom& room) {
  std::vector<std::string> pages;
  menu.MarkAt(0);
  Menu::Page page = menu.PageIn(room);
  const std::size_t count = page.pages;
  for (std::size_t number = 0; number < count; ++number) {
    EXPECT_EQ(page.number, number);
    EXPECT_EQ(page.pages, count);
    pages.push_back(std::to_string(page.first) + "+" + std::to_string(page.count) +
                    (page.heading ? ":" + std::to_string(*page.heading) : ""));
    const std::size_t first = page.first;
    menu.MarkAt(page.after);
    page = menu.PageIn(room);
    EXPECT_EQ(page.before, first);
  }
  EXPECT_EQ(page.number, 0U);
  return pages;
}

TEST(Menu, RepeatsAGroupsHeadingOnThePagesThatContinueTheGroup) {
  FakeSource source;
  auto& items = source.lists[FakeSource::kSize];
  items.resize(8);
  items[1].item.heading = true;
  items[5].item.heading = true;
  Menu menu(source);
  menu.Open(FakeSource::kSize);
  using Pages = std::vector<std::string>;
  // The first row belongs to no group.
  const MenuRoom room{.whole = 50, .footed = 34, .row = 10, .heading = 7, .most = 9};
  EXPECT_EQ(PagesOf(menu, room), (Pages{"0+2", "2+3", "5+2", "7+1"}));
  // On a full page, a repeated heading leaves room for fewer rows.
  source.repeatsHeadings = true;
  EXPECT_EQ(PagesOf(menu, room), (Pages{"0+2", "2+2:1", "4+2:1", "6+2:5"}));
  // A page that begins with a group's first row has only that row's heading.
  EXPECT_EQ(PagesOf(menu, {.whole = 50, .footed = 40, .row = 10, .heading = 7, .most = 9}),
            (Pages{"0+3", "3+2:1", "5+3"}));
  // A list on one page repeats no heading.
  EXPECT_EQ(PagesOf(menu, {.whole = 94, .footed = 40, .row = 10, .heading = 7, .most = 9}), (Pages{"0+8"}));
}

TEST(Menu, LeavesARepeatedHeadingOutWhereARowWouldNotFitUnderIt) {
  FakeSource source;
  auto& items = source.lists[FakeSource::kSize];
  items.resize(3);
  items[0].item.heading = true;
  source.repeatsHeadings = true;
  Menu menu(source);
  menu.Open(FakeSource::kSize);
  using Pages = std::vector<std::string>;
  EXPECT_EQ(PagesOf(menu, {.whole = 20, .footed = 17, .row = 10, .heading = 7, .most = 9}),
            (Pages{"0+1", "1+1:0", "2+1:0"}));
  EXPECT_EQ(PagesOf(menu, {.whole = 20, .footed = 16, .row = 10, .heading = 7, .most = 9}),
            (Pages{"0+1", "1+1", "2+1"}));
}

TEST(Menu, MakesRoomForAThirdLineAndABarInTheRowsThatHaveThem) {
  FakeSource source;
  auto& items = source.lists[FakeSource::kSize];
  items[0].item.second = true;
  items[0].item.third = true;
  items[0].item.bar = true;
  Menu menu(source);
  menu.Open(FakeSource::kSize);
  // The first row is 26 pixels high: 10, two more lines of 6, and a bar of 4.
  menu.MarkAt(0);
  EXPECT_EQ(menu.PageIn({.whole = 66, .footed = 40, .row = 10, .second = 6, .bar = 4, .most = 9}).pages, 1U);
  const Menu::Page first = menu.PageIn({.whole = 65, .footed = 46, .row = 10, .second = 6, .bar = 4, .most = 9});
  EXPECT_EQ(first.pages, 2U);
  EXPECT_EQ(first.count, 3U);
  EXPECT_EQ(menu.PageIn({.whole = 65, .footed = 45, .row = 10, .second = 6, .bar = 4, .most = 9}).count, 2U);
}

TEST(Menu, LeavesATapOnATabOrOnAHeadingsDetailToItsScreen) {
  FakeSource source;
  Menu menu(source);
  menu.Open(FakeSource::kTop);
  menu.MarkAt(2);
  EXPECT_EQ(menu.Tap(TapOn(menu, MenuTap::Kind::kTab, 1)), Result::kNothing);
  EXPECT_EQ(menu.Tap(TapOn(menu, MenuTap::Kind::kDetail, 1)), Result::kNothing);
  EXPECT_EQ(menu.Mark(), 2U);
  EXPECT_EQ(menu.Depth(), 1U);
  EXPECT_TRUE(source.chosen.empty());
}

TEST(Menu, TogglesAnItemInsteadOfChoosingItAtATapOnItsSwitch) {
  FakeSource source;
  Menu menu(source);
  menu.Open(FakeSource::kTop);
  source.after = MenuAfter::kStay;
  // Font opens a list, but a tap on Font's switch does not open it.
  EXPECT_EQ(menu.Tap(TapOn(menu, MenuTap::Kind::kSwitch, 0)), Result::kChosen);
  EXPECT_EQ(menu.Depth(), 1U);
  EXPECT_EQ(menu.Tap(TapOn(menu, MenuTap::Kind::kSwitch, 2)), Result::kChosen);
  EXPECT_EQ(menu.Mark(), 2U);
  EXPECT_EQ(source.toggled, (std::vector<std::string>{"Font", "Screenshot"}));
  EXPECT_TRUE(source.chosen.empty());

  // The menu ignores an index past the end, and a tap on a list that is no longer
  // open.
  EXPECT_EQ(menu.Tap(TapOn(menu, MenuTap::Kind::kSwitch, 4)), Result::kNothing);
  MenuTap stale = TapOn(menu, MenuTap::Kind::kSwitch, 0);
  stale.list = FakeSource::kFont;
  EXPECT_EQ(menu.Tap(stale), Result::kNothing);
  EXPECT_EQ(menu.Mark(), 2U);
  EXPECT_EQ(source.toggled.size(), 2U);

  source.after = MenuAfter::kClose;
  EXPECT_EQ(menu.Tap(TapOn(menu, MenuTap::Kind::kSwitch, 1)), Result::kClosed);
  EXPECT_FALSE(menu.IsOpen());
}

TEST(Menu, MovesTheMarkAroundTheListInEitherDirection) {
  FakeSource source;
  Menu menu(source);
  menu.Open(FakeSource::kTop);
  EXPECT_EQ(menu.Act(Action::kNext), Result::kMoved);
  EXPECT_EQ(menu.Mark(), 1U);
  EXPECT_EQ(menu.Act(Action::kPrevious), Result::kMoved);
  EXPECT_EQ(menu.Act(Action::kPrevious), Result::kMoved);
  EXPECT_EQ(menu.Mark(), 3U);  // The mark wraps to the last item.
  EXPECT_EQ(menu.Act(Action::kNext), Result::kMoved);
  EXPECT_EQ(menu.Mark(), 0U);  // The mark wraps to the first item.
}

TEST(Menu, OpensANestedListWithTheMarkOnTheOptionInForce) {
  FakeSource source;
  Menu menu(source);
  menu.Open(FakeSource::kTop);
  EXPECT_EQ(menu.Act(Action::kSelect), Result::kEntered);
  EXPECT_EQ(menu.List(), FakeSource::kFont);
  EXPECT_EQ(menu.Depth(), 2U);
  EXPECT_EQ(menu.Mark(), 0U);  // The list has no options.
  EXPECT_EQ(menu.Act(Action::kSelect), Result::kEntered);
  EXPECT_EQ(menu.List(), FakeSource::kSize);
  EXPECT_EQ(menu.Depth(), 3U);
  EXPECT_EQ(menu.Mark(), 2U);  // 30, the current size.
}

TEST(Menu, ChoosesAnOptionAndGoesUpAListAsTheScreenDecides) {
  FakeSource source;
  Menu menu(source);
  menu.Open(FakeSource::kTop);
  static_cast<void>(menu.Act(Action::kSelect));
  static_cast<void>(menu.Act(Action::kNext));
  static_cast<void>(menu.Act(Action::kSelect));  // Open the typefaces.
  EXPECT_EQ(menu.Mark(), 0U);                    // Serif, the current typeface.
  static_cast<void>(menu.Act(Action::kNext));
  EXPECT_EQ(menu.Act(Action::kSelect), Result::kChosen);
  EXPECT_EQ(source.chosen, std::vector<std::string>({"Sans"}));
  // The menu goes up to the list of fonts, where the mark has not moved.
  EXPECT_EQ(menu.List(), FakeSource::kFont);
  EXPECT_EQ(menu.Mark(), 1U);
  // When the list opens again, the mark is on the new current option.
  static_cast<void>(menu.Act(Action::kSelect));
  EXPECT_EQ(menu.Mark(), 1U);
}

TEST(Menu, ChoosesAnActionAndStaysOrClosesAsTheScreenDecides) {
  FakeSource source;
  Menu menu(source);
  menu.Open(FakeSource::kTop);
  static_cast<void>(menu.Act(Action::kNext));
  static_cast<void>(menu.Act(Action::kNext));
  source.after = MenuAfter::kStay;
  EXPECT_EQ(menu.Act(Action::kSelect), Result::kChosen);
  EXPECT_TRUE(menu.IsOpen());
  EXPECT_EQ(menu.Mark(), 2U);
  source.after = MenuAfter::kClose;
  EXPECT_EQ(menu.Act(Action::kSelect), Result::kClosed);
  EXPECT_FALSE(menu.IsOpen());
  EXPECT_EQ(source.chosen, std::vector<std::string>({"Screenshot", "Screenshot"}));
}

TEST(Menu, IgnoresSelectAndTapsOnPlainText) {
  FakeSource source;
  source.lists[FakeSource::kTop].push_back({"Version", {.kind = MenuItem::Kind::kText}});
  Menu menu(source);
  menu.Open(FakeSource::kTop);
  // A tap does not move the mark, so the screen does not draw the page again.
  EXPECT_EQ(menu.Tap(TapOn(menu, MenuTap::Kind::kItem, 4)), Result::kNothing);
  EXPECT_EQ(menu.Mark(), 0U);
  // The buttons can move the mark to the row, and from there to the next row.
  EXPECT_EQ(menu.Act(Action::kPrevious), Result::kMoved);
  EXPECT_EQ(menu.Mark(), 4U);
  EXPECT_EQ(menu.Act(Action::kSelect), Result::kNothing);
  EXPECT_TRUE(menu.IsOpen());
  EXPECT_TRUE(source.chosen.empty());
}

TEST(Menu, GoesBackUpAListAndClosesFromTheTop) {
  FakeSource source;
  Menu menu(source);
  menu.Open(FakeSource::kTop);
  static_cast<void>(menu.Act(Action::kSelect));
  static_cast<void>(menu.Act(Action::kSelect));
  EXPECT_EQ(menu.Act(Action::kBack), Result::kLeft);
  EXPECT_EQ(menu.List(), FakeSource::kFont);
  EXPECT_EQ(menu.Act(Action::kBack), Result::kLeft);
  EXPECT_EQ(menu.List(), FakeSource::kTop);
  EXPECT_EQ(menu.Act(Action::kBack), Result::kClosed);
  EXPECT_FALSE(menu.IsOpen());
  EXPECT_EQ(menu.Act(Action::kNext), Result::kNothing);
}

TEST(Menu, ClosesFromAnyListAtTheMenuAction) {
  FakeSource source;
  Menu menu(source);
  menu.Open(FakeSource::kTop);
  static_cast<void>(menu.Act(Action::kSelect));
  static_cast<void>(menu.Act(Action::kSelect));
  EXPECT_EQ(menu.Act(Action::kMenu), Result::kClosed);
  EXPECT_FALSE(menu.IsOpen());
  EXPECT_TRUE(source.chosen.empty());
}

TEST(Menu, DoesNothingInAnEmptyList) {
  FakeSource source;
  Menu menu(source);
  menu.Open(FakeSource::kTop);
  static_cast<void>(menu.Act(Action::kNext));
  EXPECT_EQ(menu.Act(Action::kSelect), Result::kEntered);
  EXPECT_EQ(menu.Act(Action::kNext), Result::kNothing);
  EXPECT_EQ(menu.Act(Action::kSelect), Result::kNothing);
  EXPECT_EQ(menu.Act(Action::kBack), Result::kLeft);
}

TEST(Menu, OpensNoListDeeperThanItsDepthLimit) {
  FakeSource source;
  Menu menu(source);
  menu.Open(FakeSource::kTop);
  static_cast<void>(menu.Act(Action::kPrevious));  // Mark "Deeper".
  for (std::size_t depth = 1; depth < Menu::kMostDepth; ++depth) {
    EXPECT_EQ(menu.Act(Action::kSelect), Result::kEntered);
  }
  EXPECT_EQ(menu.Depth(), Menu::kMostDepth);
  EXPECT_EQ(menu.Act(Action::kSelect), Result::kNothing);
  EXPECT_EQ(menu.Depth(), Menu::kMostDepth);
}

TEST(Menu, KeepsTheMarkWithinAListThatHasGrownShorter) {
  FakeSource source;
  Menu menu(source);
  menu.Open(FakeSource::kTop);
  static_cast<void>(menu.Act(Action::kPrevious));
  EXPECT_EQ(menu.Mark(), 3U);
  source.lists[FakeSource::kTop].resize(2);
  static_cast<void>(menu.Act(Action::kNone));
  EXPECT_EQ(menu.Mark(), 1U);
}

// Opens the list of five sizes, with the mark on the third.
void OpenTheSizes(Menu& menu) {
  menu.Open(FakeSource::kTop);
  static_cast<void>(menu.Act(Action::kSelect));
  static_cast<void>(menu.Act(Action::kSelect));
}

TEST(Menu, DividesAListIntoPagesOfAsManyRowsAsFitAndFindsTheMarksPage) {
  FakeSource source;
  Menu menu(source);
  OpenTheSizes(menu);
  // Before the first UseRoom(), the list has one page.
  EXPECT_EQ(menu.ShownPage().pages, 1U);
  EXPECT_EQ(menu.ShownPage().count, 5U);
  // Five rows of 10 pixels fit in 50 pixels without a foot.
  const Menu::Page whole = menu.PageIn({.whole = 50, .footed = 45, .row = 10, .most = 24});
  EXPECT_EQ(whole.first, 0U);
  EXPECT_EQ(whole.count, 5U);
  EXPECT_EQ(whole.pages, 1U);
  // They do not fit in 49 pixels, so the pages have a foot and two rows each.
  const Menu::Page second = menu.PageIn({.whole = 49, .footed = 29, .row = 10, .most = 24});
  EXPECT_EQ(second.first, 2U);
  EXPECT_EQ(second.count, 2U);
  EXPECT_EQ(second.number, 1U);
  EXPECT_EQ(second.pages, 3U);
  EXPECT_EQ(second.before, 0U);
  EXPECT_EQ(second.after, 4U);
  // MenuRoom::most limits the rows of a page, and each page has at least one.
  EXPECT_EQ(menu.PageIn({.whole = 500, .footed = 400, .row = 10, .most = 3}).pages, 2U);
  EXPECT_EQ(menu.PageIn({.whole = 5, .footed = 5, .row = 10, .most = 24}).pages, 5U);
}

TEST(Menu, CountsTheHeightOfARowsSecondLineInItsPages) {
  FakeSource source;
  source.lists[FakeSource::kSize][0].item.second = true;
  source.lists[FakeSource::kSize][3].item.second = true;
  Menu menu(source);
  OpenTheSizes(menu);
  // The rows are 18, 10, 10, 18, and 10 pixels high, and a page with a foot has
  // 40 pixels.
  const MenuRoom room{.whole = 65, .footed = 40, .row = 10, .second = 8, .most = 24};
  const Menu::Page first = menu.PageIn(room);
  EXPECT_EQ(first.first, 0U);
  EXPECT_EQ(first.count, 3U);
  EXPECT_EQ(first.pages, 2U);
  EXPECT_EQ(first.after, 3U);
  EXPECT_EQ(menu.PageIn({.whole = 66, .footed = 40, .row = 10, .second = 8, .most = 24}).pages, 1U);
}

TEST(Menu, TurnsThePagesOfALongListAroundTheListAndDoesNothingOnAShortOne) {
  FakeSource source;
  Menu menu(source);
  OpenTheSizes(menu);
  // The list has one page, so these actions do nothing.
  EXPECT_EQ(menu.Act(Action::kNextChapter), Result::kNothing);
  EXPECT_EQ(menu.Act(Action::kPreviousChapter), Result::kNothing);
  EXPECT_EQ(menu.Mark(), 2U);
  // With two rows on a page, the mark moves to the first item of each page.
  menu.UseRoom({.whole = 49, .footed = 29, .row = 10, .most = 24});
  EXPECT_EQ(menu.Act(Action::kNextChapter), Result::kMoved);
  EXPECT_EQ(menu.Mark(), 4U);
  EXPECT_EQ(menu.Act(Action::kNextChapter), Result::kMoved);
  EXPECT_EQ(menu.Mark(), 0U);  // The mark wraps to the first page.
  EXPECT_EQ(menu.Act(Action::kPreviousChapter), Result::kMoved);
  EXPECT_EQ(menu.Mark(), 4U);  // The mark wraps to the last page.
  EXPECT_EQ(menu.Act(Action::kPreviousChapter), Result::kMoved);
  EXPECT_EQ(menu.Mark(), 2U);
  EXPECT_EQ(menu.List(), FakeSource::kSize);
  EXPECT_TRUE(source.chosen.empty());
}

// A menu with an open list of `pages` pages, each with two items.
struct LongList {
  explicit LongList(std::size_t pages) {
    auto& items = source.lists[FakeSource::kSize];
    items.assign(2 * pages, {"item", {.kind = MenuItem::Kind::kOption}});
    menu.UseRoom({.whole = 20, .footed = 20, .row = 10, .heading = 5, .most = 24});
    menu.Open(FakeSource::kSize);
  }
  // Acts on a press of the button of `action`, and then on its hold.
  Result Hold(Action action) {
    static_cast<void>(menu.Act(action));
    return menu.Act(action == Action::kNextChapter ? Action::kSkipAhead : Action::kSkipBack);
  }

  FakeSource source;
  Menu menu{source};
};

TEST(Menu, SkipsTenPagesFromThePageOfThePressWhileItsButtonIsHeld) {
  static_assert(Menu::kSkipPages == 10);
  LongList list(30);
  // The mark starts on the second item of its page, and ends on the first item of
  // the new page.
  list.menu.MarkAt(7);
  EXPECT_EQ(list.Hold(Action::kNextChapter), Result::kMoved);
  EXPECT_EQ(list.menu.Mark(), 26U);
  EXPECT_EQ(list.menu.ShownPage().number, 13U);
  // A second hold without a new press has no effect.
  EXPECT_EQ(list.menu.Act(Action::kSkipAhead), Result::kNothing);
  EXPECT_EQ(list.menu.Mark(), 26U);
  EXPECT_EQ(list.Hold(Action::kPreviousChapter), Result::kMoved);
  EXPECT_EQ(list.menu.Mark(), 6U);
  EXPECT_TRUE(list.source.chosen.empty());

  // Headings make the pages unequal, so the menu has to visit every item to
  // divide the list.
  for (std::size_t item = 0; item < 60; item += 7) {
    list.source.lists[FakeSource::kSize][item].item.heading = true;
  }
  const std::vector<std::string> pages =
      PagesOf(list.menu, {.whole = 20, .footed = 20, .row = 10, .heading = 5, .most = 24});
  ASSERT_GT(pages.size(), 20U);
  list.menu.MarkAt(0);
  EXPECT_EQ(list.Hold(Action::kNextChapter), Result::kMoved);
  const Menu::Page page = list.menu.ShownPage();
  EXPECT_EQ(page.number, 10U);
  EXPECT_EQ(list.menu.Mark(), page.first);
  EXPECT_EQ(std::to_string(page.first) + "+" + std::to_string(page.count), pages[10]);
}

TEST(Menu, SkipsTenPagesOfProse) {
  FakeSource source;
  source.WriteProse(300);
  Menu menu(source);
  menu.Open(FakeSource::kProse);
  menu.UseRoom(kProseRoom);
  EXPECT_EQ(menu.Act(Action::kNextChapter), Result::kMoved);
  EXPECT_EQ(menu.ShownPage().number, 1U);
  EXPECT_EQ(menu.Act(Action::kSkipAhead), Result::kMoved);
  EXPECT_EQ(menu.ShownPage().number, 10U);
  EXPECT_EQ(menu.Mark(), menu.ShownPage().first);
  EXPECT_EQ(menu.Act(Action::kPreviousChapter), Result::kMoved);
  EXPECT_EQ(menu.Act(Action::kSkipBack), Result::kMoved);
  EXPECT_EQ(menu.ShownPage().number, 0U);
}

TEST(Menu, StopsASkipAtTheFirstAndTheLastPage) {
  LongList list(30);
  list.menu.MarkAt(6);
  EXPECT_EQ(list.Hold(Action::kPreviousChapter), Result::kMoved);
  EXPECT_EQ(list.menu.Mark(), 0U);
  list.menu.MarkAt(50);
  EXPECT_EQ(list.Hold(Action::kNextChapter), Result::kMoved);
  EXPECT_EQ(list.menu.Mark(), 58U);
  // The press shows the last page, so the hold has nothing left to skip.
  list.menu.MarkAt(57);
  EXPECT_EQ(list.Hold(Action::kNextChapter), Result::kNothing);
  EXPECT_EQ(list.menu.Mark(), 58U);

  // A press on the last page wraps to the first page, and its hold returns to the
  // last. The reverse is true for a press on the first page.
  list.menu.MarkAt(59);
  EXPECT_EQ(list.menu.Act(Action::kNextChapter), Result::kMoved);
  EXPECT_EQ(list.menu.Mark(), 0U);
  EXPECT_EQ(list.menu.Act(Action::kSkipAhead), Result::kMoved);
  EXPECT_EQ(list.menu.Mark(), 58U);
  list.menu.MarkAt(1);
  EXPECT_EQ(list.menu.Act(Action::kPreviousChapter), Result::kMoved);
  EXPECT_EQ(list.menu.Mark(), 58U);
  EXPECT_EQ(list.menu.Act(Action::kSkipBack), Result::kMoved);
  EXPECT_EQ(list.menu.Mark(), 0U);
}

TEST(Menu, SkipsPagesOnlyInAListOfMoreThanItSkips) {
  LongList longer(11);
  EXPECT_TRUE(longer.menu.ShownPage().Skips());
  EXPECT_EQ(longer.Hold(Action::kNextChapter), Result::kMoved);
  EXPECT_EQ(longer.menu.Mark(), 20U);
  LongList shorter(10);
  EXPECT_FALSE(shorter.menu.ShownPage().Skips());
  EXPECT_EQ(shorter.Hold(Action::kNextChapter), Result::kNothing);
  EXPECT_EQ(shorter.menu.Mark(), 2U);
}

TEST(Menu, SkipsPagesOnlyWhereTheActionBeforeTurnedOneTheSameWay) {
  LongList list(30);
  const auto skips = [&list] {
    const std::size_t was = list.menu.Mark();
    EXPECT_EQ(list.menu.Act(Action::kSkipAhead), Result::kNothing);
    EXPECT_EQ(list.menu.Mark(), was);
  };
  skips();
  static_cast<void>(list.menu.Act(Action::kPreviousChapter));
  skips();
  static_cast<void>(list.menu.Act(Action::kNextChapter));
  static_cast<void>(list.menu.Act(Action::kNext));
  skips();
  static_cast<void>(list.menu.Act(Action::kNextChapter));
  static_cast<void>(list.menu.Tap({}));
  skips();
  static_cast<void>(list.menu.Act(Action::kNextChapter));
  list.menu.EndTurn();
  skips();
  static_cast<void>(list.menu.Act(Action::kNextChapter));
  list.menu.Open(FakeSource::kSize);
  skips();
  list.menu.Close();
  EXPECT_EQ(list.Hold(Action::kNextChapter), Result::kNothing);

  // The library marks the same item again after it has listed the books, which
  // must not cancel the skip.
  list.menu.Open(FakeSource::kSize);
  static_cast<void>(list.menu.Act(Action::kNextChapter));
  list.menu.MarkAt(list.menu.Mark());
  EXPECT_EQ(list.menu.Act(Action::kSkipAhead), Result::kMoved);
  EXPECT_EQ(list.menu.Mark(), 20U);

  // The list can become shorter between the press and its hold.
  static_cast<void>(list.menu.Act(Action::kNextChapter));
  list.source.lists[FakeSource::kSize].resize(3);
  EXPECT_EQ(list.menu.Act(Action::kSkipAhead), Result::kNothing);
  EXPECT_EQ(list.menu.Mark(), 2U);
}

TEST(Menu, ActsOnATappedItemAsSelectDoesOnTheMarkedOne) {
  FakeSource source;
  Menu menu(source);
  menu.Open(FakeSource::kTop);
  // A list opens with the mark on its current option.
  EXPECT_EQ(menu.Tap(TapOn(menu, MenuTap::Kind::kItem, 0)), Result::kEntered);
  EXPECT_EQ(menu.Tap(TapOn(menu, MenuTap::Kind::kItem, 1)), Result::kEntered);
  EXPECT_EQ(menu.List(), FakeSource::kTypeface);
  EXPECT_EQ(menu.Mark(), 0U);
  // FakeSource goes up a list after an option. The mark moves to the item that
  // the finger tapped.
  EXPECT_EQ(menu.Tap(TapOn(menu, MenuTap::Kind::kItem, 1)), Result::kChosen);
  EXPECT_EQ(source.chosen, std::vector<std::string>({"Sans"}));
  EXPECT_EQ(menu.List(), FakeSource::kFont);
  EXPECT_EQ(menu.Mark(), 1U);
  // This action closes the menu.
  menu.Open(FakeSource::kTop);
  EXPECT_EQ(menu.Tap(TapOn(menu, MenuTap::Kind::kItem, 2)), Result::kClosed);
  EXPECT_FALSE(menu.IsOpen());
  EXPECT_EQ(source.chosen, std::vector<std::string>({"Sans", "Screenshot"}));
}

TEST(Menu, GoesBackUpAListAndClosesFromTheTopAtATapOnBack) {
  FakeSource source;
  Menu menu(source);
  menu.Open(FakeSource::kTop);
  static_cast<void>(menu.Act(Action::kSelect));
  EXPECT_EQ(menu.Tap(TapOn(menu, MenuTap::Kind::kBack)), Result::kLeft);
  EXPECT_EQ(menu.List(), FakeSource::kTop);
  EXPECT_EQ(menu.Tap(TapOn(menu, MenuTap::Kind::kBack)), Result::kClosed);
  EXPECT_FALSE(menu.IsOpen());
}

TEST(Menu, DoesWhatItsSourceReturnsForATapOnTheTitlesDetail) {
  FakeSource source;
  Menu menu(source);
  menu.Open(FakeSource::kTop);
  static_cast<void>(menu.Act(Action::kSelect));
  source.after = MenuAfter::kStay;
  EXPECT_EQ(menu.Tap(TapOn(menu, MenuTap::Kind::kTitleDetail)), Result::kChosen);
  EXPECT_EQ(menu.List(), FakeSource::kFont);
  source.after = MenuAfter::kUp;
  EXPECT_EQ(menu.Tap(TapOn(menu, MenuTap::Kind::kTitleDetail)), Result::kChosen);
  EXPECT_EQ(menu.List(), FakeSource::kTop);
  source.after = MenuAfter::kClose;
  EXPECT_EQ(menu.Tap(TapOn(menu, MenuTap::Kind::kTitleDetail)), Result::kClosed);
  EXPECT_FALSE(menu.IsOpen());
  EXPECT_EQ(source.chosen,
            std::vector<std::string>({"the detail of list 1", "the detail of list 1", "the detail of list 0"}));
}

TEST(Menu, MovesTheMarkToTheWindowThatATapOnTheFootNames) {
  FakeSource source;
  Menu menu(source);
  menu.Open(FakeSource::kTop);
  static_cast<void>(menu.Act(Action::kSelect));
  static_cast<void>(menu.Act(Action::kSelect));  // Open the sizes, with the mark on the third.
  EXPECT_EQ(menu.Tap(TapOn(menu, MenuTap::Kind::kLater, 4)), Result::kMoved);
  EXPECT_EQ(menu.Mark(), 4U);
  EXPECT_EQ(menu.Tap(TapOn(menu, MenuTap::Kind::kEarlier, 2)), Result::kMoved);
  EXPECT_EQ(menu.Mark(), 2U);
  EXPECT_TRUE(source.chosen.empty());
}

TEST(Menu, DoesNothingAtATapOnNothingOrOnWhatTheListNoLongerHas) {
  FakeSource source;
  Menu menu(source);
  EXPECT_EQ(menu.Tap(TapOn(menu, MenuTap::Kind::kItem, 0)), Result::kNothing);  // The menu is closed.
  menu.Open(FakeSource::kTop);
  EXPECT_EQ(menu.Tap({}), Result::kNothing);
  EXPECT_EQ(menu.Tap(TapOn(menu, MenuTap::Kind::kItem, 4)), Result::kNothing);
  EXPECT_EQ(menu.Tap(TapOn(menu, MenuTap::Kind::kLater, 4)), Result::kNothing);
  EXPECT_EQ(menu.Mark(), 0U);
  EXPECT_TRUE(menu.IsOpen());
  EXPECT_TRUE(source.chosen.empty());
}

TEST(Menu, DoesNothingAtATapOnAListThatIsNoLongerShown) {
  FakeSource source;
  Menu menu(source);
  menu.Open(FakeSource::kTop);
  // The finger taps the top list, which the panel still shows after a press has
  // opened the list of fonts.
  const MenuTap onTop = TapOn(menu, MenuTap::Kind::kItem, 2);
  static_cast<void>(menu.Act(Action::kSelect));
  EXPECT_EQ(menu.Tap(onTop), Result::kNothing);
  EXPECT_EQ(menu.List(), FakeSource::kFont);
  EXPECT_EQ(menu.Mark(), 0U);
  // A list can open itself, so the tap's depth must match too.
  Menu deep(source);
  deep.Open(FakeSource::kTop);
  static_cast<void>(deep.Act(Action::kPrevious));  // Mark "Deeper".
  static_cast<void>(deep.Act(Action::kSelect));
  const MenuTap again = TapOn(deep, MenuTap::Kind::kItem, 1);
  static_cast<void>(deep.Act(Action::kSelect));
  EXPECT_EQ(deep.Tap(again), Result::kNothing);
  EXPECT_EQ(deep.Depth(), 3U);
  EXPECT_EQ(deep.Mark(), 0U);
  EXPECT_TRUE(source.chosen.empty());
}

TEST(Menu, MovesTheMarkToATappedListThatWouldBeTooDeepToOpen) {
  FakeSource source;
  Menu menu(source);
  menu.Open(FakeSource::kTop);
  static_cast<void>(menu.Act(Action::kPrevious));  // Mark "Deeper".
  for (std::size_t depth = 1; depth < Menu::kMostDepth; ++depth) {
    static_cast<void>(menu.Act(Action::kSelect));
  }
  ASSERT_EQ(menu.Depth(), Menu::kMostDepth);
  ASSERT_EQ(menu.Mark(), 0U);
  // The item opens no list at this depth, but the mark moves to it.
  EXPECT_EQ(menu.Tap(TapOn(menu, MenuTap::Kind::kItem, 1)), Result::kMoved);
  EXPECT_EQ(menu.Mark(), 1U);
  EXPECT_EQ(menu.Depth(), Menu::kMostDepth);
  // The mark is already on the item.
  EXPECT_EQ(menu.Tap(TapOn(menu, MenuTap::Kind::kItem, 1)), Result::kNothing);
}

}  // namespace
