#include "reader/menu.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "reader/actions.h"

namespace {

using bn::reader::Action;
using bn::reader::Menu;
using bn::reader::MenuAfter;
using bn::reader::MenuItem;
using Result = bn::reader::Menu::Result;

// A screen's menu of the kind a reading screen has: a top list that holds a
// list of fonts, which holds lists of sizes and of typefaces, and an action.
// The source keeps each list's items, and records what was chosen.
class FakeSource final : public bn::reader::MenuSource {
 public:
  enum : std::uint8_t { kTop, kFont, kSize, kTypeface, kEmpty, kDeep };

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
    // A list whose item opens the same list again, to any depth.
    lists[kDeep] = {{"Again", {.kind = MenuItem::Kind::kList, .list = kDeep}}};
  }

  std::string MenuTitle(std::uint16_t list) const override { return "list " + std::to_string(list); }
  std::size_t MenuCount(std::uint16_t list) const override { return lists[list].size(); }
  std::string MenuLabel(std::uint16_t list, std::size_t index) const override { return lists[list][index].label; }
  MenuItem MenuItemAt(std::uint16_t list, std::size_t index) const override { return lists[list][index].item; }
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

  std::vector<Entry> lists[6];
  std::vector<std::string> chosen;
  MenuAfter after = MenuAfter::kClose;
};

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
  // Right opens a list as select does.
  EXPECT_EQ(menu.Act(Action::kNextChapter), Result::kEntered);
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

TEST(Menu, GoesBackUpAListAndClosesFromTheTop) {
  FakeSource source;
  Menu menu(source);
  menu.Open(FakeSource::kTop);
  static_cast<void>(menu.Act(Action::kSelect));
  static_cast<void>(menu.Act(Action::kSelect));
  EXPECT_EQ(menu.Act(Action::kBack), Result::kLeft);
  EXPECT_EQ(menu.List(), FakeSource::kFont);
  // Left goes back as back does.
  EXPECT_EQ(menu.Act(Action::kPreviousChapter), Result::kLeft);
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

TEST(Menu, ReturnsTheStartOfTheWindowThatContainsTheMark) {
  FakeSource source;
  Menu menu(source);
  menu.Open(FakeSource::kTop);
  static_cast<void>(menu.Act(Action::kSelect));
  static_cast<void>(menu.Act(Action::kSelect));  // The five sizes, with the mark on the third.
  EXPECT_EQ(menu.FirstShown(2), 2U);
  EXPECT_EQ(menu.FirstShown(5), 0U);
  static_cast<void>(menu.Act(Action::kNext));
  static_cast<void>(menu.Act(Action::kNext));
  EXPECT_EQ(menu.FirstShown(2), 4U);
  EXPECT_EQ(menu.FirstShown(0), 0U);
}

}  // namespace
