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

// A screen's menu of the kind a reading screen has: a top list that holds a
// list of fonts, which holds lists of sizes and of typefaces, and an action.
// The source keeps each list's items, and records what was chosen.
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
    // A list whose items open the same list again, to any depth.
    lists[kDeep] = {{"Again", {.kind = MenuItem::Kind::kList, .list = kDeep}},
                    {"Again too", {.kind = MenuItem::Kind::kList, .list = kDeep}}};
  }

  // Gives the list of prose `count` lines.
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

  bool singleLine = false;
  bool allSecond = false;
  bool repeatsHeadings = false;
  mutable std::size_t itemsRead = 0;
  std::vector<Entry> lists[7];
  std::vector<std::string> chosen;
  MenuAfter after = MenuAfter::kClose;
};

// A tap on what `kind` and `index` name in the list that `menu` shows, as
// MenuDrawer::Spots::At() reports one.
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
}

TEST(Menu, FitsMoreFiguresThanRowsToChooseOnAPage) {
  FakeSource source;
  Menu menu(source);
  menu.Open(FakeSource::kSize);
  ASSERT_EQ(source.lists[FakeSource::kSize].size(), 5U);
  // Five figures take 50 pixels, and five rows for a finger take 85.
  const MenuRoom room{.whole = 60, .footed = 45, .row = 10, .least = 17, .most = 9};
  EXPECT_EQ(menu.PageIn(room).count, 2U);
  EXPECT_EQ(menu.PageIn(room).pages, 3U);
  for (auto& entry : source.lists[FakeSource::kSize]) {
    entry.item.figure = true;
  }
  EXPECT_EQ(menu.PageIn(room).count, 5U);
  EXPECT_EQ(menu.PageIn(room).pages, 1U);
}

// Room for 13 lines of prose on a page without a foot and 10 on a page with
// one, and for 3 rows.
constexpr MenuRoom kProseRoom = {.whole = 100, .footed = 80, .row = 30, .most = 3, .line = 7, .proseSpace = 4};

TEST(Menu, GivesAPageOfProseAsManyLinesAsFitUnderItsSpace) {
  FakeSource source;
  Menu menu(source);
  menu.Open(FakeSource::kProse);
  // Every line on one page, while they fit without a foot.
  source.WriteProse(13);
  Menu::Page page = menu.PageIn(kProseRoom);
  EXPECT_EQ(page.pages, 1U);
  EXPECT_EQ(page.count, 13U);
  // Otherwise as many as fit above a foot, however many rows a page may have.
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
  // A page too short for a line still has one.
  page = menu.PageIn({.whole = 9, .footed = 5, .row = 30, .most = 3, .line = 7, .proseSpace = 4});
  EXPECT_EQ(page.pages, 95U);
  EXPECT_EQ(page.count, 1U);
  // A text without lines, as before a screen has broken it, has one empty page.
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
  // The page after the last is the first, and the page before the first is the last.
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

  // A text on one page has no page to turn to.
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
  // Two headings and five rows: 64 in all.
  menu.MarkAt(0);
  EXPECT_EQ(menu.PageIn({.whole = 64, .footed = 40, .row = 10, .heading = 7, .most = 9}).pages, 1U);
  // The first page has room for a heading and two rows, 27, and for the second
  // heading, but not for the row under it, which takes its heading along.
  const MenuRoom room{.whole = 63, .footed = 43, .row = 10, .heading = 7, .most = 9};
  const Menu::Page first = menu.PageIn(room);
  EXPECT_EQ(first.count, 2U);
  EXPECT_EQ(first.pages, 2U);
  EXPECT_EQ(first.after, 2U);
  menu.MarkAt(4);
  const Menu::Page last = menu.PageIn(room);
  EXPECT_EQ(last.first, 2U);
  EXPECT_EQ(last.count, 3U);
  // One more pixel, and the row and its heading fit.
  menu.MarkAt(0);
  EXPECT_EQ(menu.PageIn({.whole = 63, .footed = 44, .row = 10, .heading = 7, .most = 9}).count, 3U);
}

// The pages that `menu` divides its list into in `room`, each as its first item,
// how many items it has and, after a colon, the item whose heading it repeats.
// Also checks that each page names the ones before and after it.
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
  // Rows of 10 and headings of 7. The first page has a row of no group.
  const MenuRoom room{.whole = 50, .footed = 34, .row = 10, .heading = 7, .most = 9};
  EXPECT_EQ(PagesOf(menu, room), (Pages{"0+2", "2+3", "5+2", "7+1"}));
  // A repeated heading takes the room of a row where the page would be full.
  source.repeatsHeadings = true;
  EXPECT_EQ(PagesOf(menu, room), (Pages{"0+2", "2+2:1", "4+2:1", "6+2:5"}));
  // A page that begins with a group has the group's own heading only.
  EXPECT_EQ(PagesOf(menu, {.whole = 50, .footed = 40, .row = 10, .heading = 7, .most = 9}),
            (Pages{"0+3", "3+2:1", "5+3"}));
  // So does a list that fits on one page.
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
  // A row of 10 with two more lines and a bar, 26, and four rows of 10.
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

TEST(Menu, MovesTheMarkAroundTheListInEitherDirection) {
  FakeSource source;
  Menu menu(source);
  menu.Open(FakeSource::kTop);
  EXPECT_EQ(menu.Act(Action::kNext), Result::kMoved);
  EXPECT_EQ(menu.Mark(), 1U);
  EXPECT_EQ(menu.Act(Action::kPrevious), Result::kMoved);
  EXPECT_EQ(menu.Act(Action::kPrevious), Result::kMoved);
  EXPECT_EQ(menu.Mark(), 3U);  // Around to the last.
  EXPECT_EQ(menu.Act(Action::kNext), Result::kMoved);
  EXPECT_EQ(menu.Mark(), 0U);  // And around to the first.
}

TEST(Menu, OpensANestedListWithTheMarkOnTheOptionInForce) {
  FakeSource source;
  Menu menu(source);
  menu.Open(FakeSource::kTop);
  EXPECT_EQ(menu.Act(Action::kSelect), Result::kEntered);
  EXPECT_EQ(menu.List(), FakeSource::kFont);
  EXPECT_EQ(menu.Depth(), 2U);
  EXPECT_EQ(menu.Mark(), 0U);  // It has no option.
  EXPECT_EQ(menu.Act(Action::kSelect), Result::kEntered);
  EXPECT_EQ(menu.List(), FakeSource::kSize);
  EXPECT_EQ(menu.Depth(), 3U);
  EXPECT_EQ(menu.Mark(), 2U);  // 30, the size in force.
}

TEST(Menu, ChoosesAnOptionAndGoesUpAListAsTheScreenDecides) {
  FakeSource source;
  Menu menu(source);
  menu.Open(FakeSource::kTop);
  static_cast<void>(menu.Act(Action::kSelect));
  static_cast<void>(menu.Act(Action::kNext));
  static_cast<void>(menu.Act(Action::kSelect));  // Typeface.
  EXPECT_EQ(menu.Mark(), 0U);                    // Serif, in force.
  static_cast<void>(menu.Act(Action::kNext));
  EXPECT_EQ(menu.Act(Action::kSelect), Result::kChosen);
  EXPECT_EQ(source.chosen, std::vector<std::string>({"Sans"}));
  // The menu goes up to the list of fonts, with its mark where it was.
  EXPECT_EQ(menu.List(), FakeSource::kFont);
  EXPECT_EQ(menu.Mark(), 1U);
  // When the menu opens the list again, it marks the option now in force.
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
  // A tap does not move the mark, so the panel does not refresh.
  EXPECT_EQ(menu.Tap(TapOn(menu, MenuTap::Kind::kItem, 4)), Result::kNothing);
  EXPECT_EQ(menu.Mark(), 0U);
  // The buttons can mark the row, so that they can move past it.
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
  static_cast<void>(menu.Act(Action::kPrevious));  // Deeper.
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

// The size list of five sizes, with the mark on the third.
void OpenTheSizes(Menu& menu) {
  menu.Open(FakeSource::kTop);
  static_cast<void>(menu.Act(Action::kSelect));
  static_cast<void>(menu.Act(Action::kSelect));
}

TEST(Menu, DividesAListIntoPagesOfAsManyRowsAsFitAndFindsTheMarksPage) {
  FakeSource source;
  Menu menu(source);
  OpenTheSizes(menu);
  // Until the drawer has measured a page, the list is one page.
  EXPECT_EQ(menu.ShownPage().pages, 1U);
  EXPECT_EQ(menu.ShownPage().count, 5U);
  // Rows 10 high: five fit in 50 with no foot.
  const Menu::Page whole = menu.PageIn({.whole = 50, .footed = 45, .row = 10, .most = 24});
  EXPECT_EQ(whole.first, 0U);
  EXPECT_EQ(whole.count, 5U);
  EXPECT_EQ(whole.pages, 1U);
  // A pixel less, and the list has a foot, above which two of them fit.
  const Menu::Page second = menu.PageIn({.whole = 49, .footed = 29, .row = 10, .most = 24});
  EXPECT_EQ(second.first, 2U);
  EXPECT_EQ(second.count, 2U);
  EXPECT_EQ(second.number, 1U);
  EXPECT_EQ(second.pages, 3U);
  EXPECT_EQ(second.before, 0U);
  EXPECT_EQ(second.after, 4U);
  // No page has more rows than the most, and each has one, however high.
  EXPECT_EQ(menu.PageIn({.whole = 500, .footed = 400, .row = 10, .most = 3}).pages, 2U);
  EXPECT_EQ(menu.PageIn({.whole = 5, .footed = 5, .row = 10, .most = 24}).pages, 5U);
}

TEST(Menu, CountsTheHeightOfARowsSecondLineInItsPages) {
  FakeSource source;
  // The first and the fourth size have a second line.
  source.lists[FakeSource::kSize][0].item.second = true;
  source.lists[FakeSource::kSize][3].item.second = true;
  Menu menu(source);
  OpenTheSizes(menu);
  // Rows of 18, 10, 10, 18 and 10 in pages of 40: the first three, at 38, and
  // then the other two.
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
  // One page: neither opens, chooses nor goes back.
  EXPECT_EQ(menu.Act(Action::kNextChapter), Result::kNothing);
  EXPECT_EQ(menu.Act(Action::kPreviousChapter), Result::kNothing);
  EXPECT_EQ(menu.Mark(), 2U);
  // Pages of two: the mark goes to each page's first item.
  menu.UseRoom({.whole = 49, .footed = 29, .row = 10, .most = 24});
  EXPECT_EQ(menu.Act(Action::kNextChapter), Result::kMoved);
  EXPECT_EQ(menu.Mark(), 4U);
  EXPECT_EQ(menu.Act(Action::kNextChapter), Result::kMoved);
  EXPECT_EQ(menu.Mark(), 0U);  // Around to the first page.
  EXPECT_EQ(menu.Act(Action::kPreviousChapter), Result::kMoved);
  EXPECT_EQ(menu.Mark(), 4U);  // And back to the last.
  EXPECT_EQ(menu.Act(Action::kPreviousChapter), Result::kMoved);
  EXPECT_EQ(menu.Mark(), 2U);
  EXPECT_EQ(menu.List(), FakeSource::kSize);
  EXPECT_TRUE(source.chosen.empty());
}

TEST(Menu, ActsOnATappedItemAsSelectDoesOnTheMarkedOne) {
  FakeSource source;
  Menu menu(source);
  menu.Open(FakeSource::kTop);
  // A list opens with the mark on its option in force.
  EXPECT_EQ(menu.Tap(TapOn(menu, MenuTap::Kind::kItem, 0)), Result::kEntered);
  EXPECT_EQ(menu.Tap(TapOn(menu, MenuTap::Kind::kItem, 1)), Result::kEntered);
  EXPECT_EQ(menu.List(), FakeSource::kTypeface);
  EXPECT_EQ(menu.Mark(), 0U);
  // An option is chosen, and the menu goes up as the screen decides, with the
  // mark on the item tapped.
  EXPECT_EQ(menu.Tap(TapOn(menu, MenuTap::Kind::kItem, 1)), Result::kChosen);
  EXPECT_EQ(source.chosen, std::vector<std::string>({"Sans"}));
  EXPECT_EQ(menu.List(), FakeSource::kFont);
  EXPECT_EQ(menu.Mark(), 1U);
  // An action that closes the menu.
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

TEST(Menu, MovesTheMarkToTheWindowThatATapOnTheFootNames) {
  FakeSource source;
  Menu menu(source);
  menu.Open(FakeSource::kTop);
  static_cast<void>(menu.Act(Action::kSelect));
  static_cast<void>(menu.Act(Action::kSelect));  // The five sizes, with the mark on the third.
  EXPECT_EQ(menu.Tap(TapOn(menu, MenuTap::Kind::kLater, 4)), Result::kMoved);
  EXPECT_EQ(menu.Mark(), 4U);
  EXPECT_EQ(menu.Tap(TapOn(menu, MenuTap::Kind::kEarlier, 2)), Result::kMoved);
  EXPECT_EQ(menu.Mark(), 2U);
  // Nothing is chosen.
  EXPECT_TRUE(source.chosen.empty());
}

TEST(Menu, DoesNothingAtATapOnNothingOrOnWhatTheListNoLongerHas) {
  FakeSource source;
  Menu menu(source);
  EXPECT_EQ(menu.Tap(TapOn(menu, MenuTap::Kind::kItem, 0)), Result::kNothing);  // It is closed.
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
  // A tap on Screenshot in the top list, which the panel still shows after a
  // press has opened the list of fonts.
  const MenuTap onTop = TapOn(menu, MenuTap::Kind::kItem, 2);
  static_cast<void>(menu.Act(Action::kSelect));
  EXPECT_EQ(menu.Tap(onTop), Result::kNothing);
  EXPECT_EQ(menu.List(), FakeSource::kFont);
  EXPECT_EQ(menu.Mark(), 0U);
  // Nor does a tap on a list with the same number, a list further up.
  Menu deep(source);
  deep.Open(FakeSource::kTop);
  static_cast<void>(deep.Act(Action::kPrevious));  // Deeper.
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
  static_cast<void>(menu.Act(Action::kPrevious));  // Deeper.
  for (std::size_t depth = 1; depth < Menu::kMostDepth; ++depth) {
    static_cast<void>(menu.Act(Action::kSelect));
  }
  ASSERT_EQ(menu.Depth(), Menu::kMostDepth);
  ASSERT_EQ(menu.Mark(), 0U);
  // The list opens nothing, but the mark has moved, and the screen redraws it.
  EXPECT_EQ(menu.Tap(TapOn(menu, MenuTap::Kind::kItem, 1)), Result::kMoved);
  EXPECT_EQ(menu.Mark(), 1U);
  EXPECT_EQ(menu.Depth(), Menu::kMostDepth);
  // Another tap on it changes nothing.
  EXPECT_EQ(menu.Tap(TapOn(menu, MenuTap::Kind::kItem, 1)), Result::kNothing);
}

}  // namespace
