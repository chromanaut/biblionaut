#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <random>
#include <string>
#include <vector>

#include "app/screen_switcher.h"
#include "books/card_paths.h"
#include "bundle_builder.h"
#include "core/input.h"
#include "core/light.h"
#include "core/storage.h"
#include "display_fakes.h"
#include "library/library_screen.h"
#include "library/settings_screen.h"
#include "light_fakes.h"
#include "reader/book_viewer.h"
#include "test_books.h"
#include "ui/menu_drawer.h"
#include "ui/part_spots.h"
#include "viewer_fixture.h"

// These tests press buttons and tap before the panel shows what the press would
// act on, in a book, its menu, the library, and the settings beside the library
// (docs/screen-input.md).

namespace {

using bn::core::Button;
using bn::reader::BookViewer;
using bn::test::BookChapter;
using bn::test::viewer::Fixture;
using bn::test::viewer::LongChapter;
using bn::test::viewer::Short;
using Op = bn::test::FakeDisplay::Op;

// The time of the second press of a pair: before the next turn of the loop, or
// during the refresh that the first press caused.
enum class Second : std::uint8_t { kBeforeATurn, kInTheRefresh };
constexpr std::array kBoth = {Second::kBeforeATurn, Second::kInTheRefresh};

// A device with a touch panel and no row of buttons below the page.
struct TouchFixture : Fixture {
  TouchFixture() { buttonRow = false; }
};

struct Pixel {
  std::int32_t x = 0;
  std::int32_t y = 0;
};

// Returns the middle of the row of item `index` in the list that the panel
// shows, whichever screen drew it.
Pixel RowOf(const Fixture& fixture, std::size_t index) {
  const bn::reader::SettingsScreen* settings = fixture.switcher->Settings();
  const bn::ui::MenuDrawer::Spots& spots = settings != nullptr ? settings->Menu().Lists().Spots()
                                           : fixture.switcher->Library() != nullptr
                                               ? fixture.switcher->Library()->Spots()
                                               : fixture.viewer->ShownMenuSpots();
  const bn::ui::PartSpots::Row& row = spots.parts.rows.at(index - spots.first);
  return {.x = fixture.viewer->PageWidth() / 2, .y = (row.top + row.bottom) / 2};
}

// Returns the index of the item in the viewer's list whose label begins with
// `label`.
std::size_t ItemOf(const Fixture& fixture, const std::string& label) {
  std::size_t index = 0;
  while (index < fixture.viewer->ShownMenuCount() && !fixture.viewer->ShownMenuLabel(index).starts_with(label)) {
    ++index;
  }
  EXPECT_LT(index, fixture.viewer->ShownMenuCount()) << label;
  return index;
}

// Return a pixel of Back, at the left of a title bar, and of Library, at the
// right of the title bar of the book's menu.
Pixel BackOf(const Fixture& fixture) { return {.x = fixture.viewer->PageWidth() / 4, .y = 1}; }
Pixel LibraryOf(const Fixture& fixture) { return {.x = fixture.viewer->PageWidth() - 1, .y = 1}; }

// Returns the middle of the switch in the Light row of the book's menu.
Pixel LightSwitchOf(const Fixture& fixture) {
  for (const bn::ui::PartSpots::Area& area : fixture.viewer->ShownMenuSpots().parts.areas) {
    if (area.part == bn::ui::PartSpots::Part::kSwitch) {
      return {.x = (area.left + area.right) / 2, .y = (area.top + area.bottom) / 2};
    }
  }
  ADD_FAILURE() << "the menu has no switch";
  return {};
}

void Tap(Fixture& fixture, Pixel at) {
  fixture.TouchAt(at.x, at.y);
  fixture.Settle();
}

// Taps twice on the same pixel.
void TapTwice(Fixture& fixture, Pixel at, Second second) {
  fixture.TouchAt(at.x, at.y);
  if (second == Second::kInTheRefresh) {
    fixture.TickUntilRefreshing();
  }
  fixture.TouchAt(at.x, at.y);
  fixture.Settle();
}

// Opens the menu with a swipe, and then each list in `path` with a tap.
void OpenLists(Fixture& fixture, const std::vector<std::string>& path) {
  fixture.SwipeDown();
  fixture.Settle();
  for (const std::string& label : path) {
    const std::size_t item = ItemOf(fixture, label);
    while (item >= fixture.viewer->ShownMenuSpots().first + fixture.viewer->ShownMenuSpots().parts.count) {
      fixture.Go(Button::kRight);
    }
    Tap(fixture, RowOf(fixture, item));
  }
}

// Runs turns until the panel shows a picture in black and white, but not yet its
// grays.
void TickUntilTheGrays(Fixture& fixture) {
  const std::size_t refreshes = fixture.display.Count(Op::kRefresh);
  const std::size_t shown = fixture.viewer->Shown();
  for (int turn = 0;
       turn < 1000 && (fixture.display.Count(Op::kRefresh) == refreshes || fixture.planes.LastShow().shownAtUs == 0);
       ++turn) {
    fixture.display.busy = false;
    fixture.switcher->Tick();
  }
  ASSERT_GT(fixture.display.Count(Op::kRefresh), refreshes);
  ASSERT_NE(fixture.planes.LastShow().shownAtUs, 0U);
  ASSERT_EQ(fixture.viewer->Shown(), shown) << "the page has no grays to show";
}

// Returns a chapter of three pages, in a letter that the test's fonts draw in
// gray.
BookChapter GrayChapter() {
  BookChapter chapter = Short(27);
  for (bn::test::BookBlock& block : chapter.blocks) {
    block = bn::test::BookParagraph("yy");
  }
  return chapter;
}

// Opens a book of three chapters at the second page of the first chapter. The
// contents list every chapter.
void OpenThreeChapters(Fixture& fixture) {
  fixture.Book("book", {GrayChapter(), GrayChapter(), GrayChapter()}, 700, {}, {},
               {.title = "",
                .contents = {{.depth = 0, .document = 0, .id = "", .label = "y one"},
                             {.depth = 0, .document = 1, .id = "", .label = "y two"},
                             {.depth = 0, .document = 2, .id = "", .label = "y three"}}});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
}

TEST(EarlyPresses, TwoTapsOnAnItemOpenItsListAndChooseNothingInIt) {
  for (const Second second : kBoth) {
    TouchFixture fixture;
    OpenThreeChapters(fixture);
    const std::string page = fixture.Where();
    OpenLists(fixture, {});
    TapTwice(fixture, RowOf(fixture, ItemOf(fixture, "Contents")), second);
    ASSERT_TRUE(fixture.viewer->MenuOpen()) << fixture.AllLines();
    EXPECT_EQ(fixture.viewer->ShownMenuTitle(), "Contents");
    EXPECT_EQ(fixture.Where(), page);
    // A tap counts once the panel shows the list.
    Tap(fixture, RowOf(fixture, 2));
    EXPECT_FALSE(fixture.viewer->MenuOpen());
    EXPECT_EQ(fixture.Where(), "chapter 3 at 0+0");
  }
}

TEST(EarlyPresses, TwoTapsOnAllHistoryClearNothingAndLeaveTheConfirmationOpen) {
  for (const Second second : kBoth) {
    TouchFixture fixture;
    fixture.Book("book", {LongChapter()});
    fixture.Start();
    fixture.Settle();
    OpenLists(fixture, {"Reading statistics", "Manage statistics"});
    ASSERT_EQ(fixture.viewer->ShownMenuTitle(), "Manage statistics") << fixture.AllLines();
    const bn::ui::PartSpots::Row row = fixture.viewer->ShownMenuSpots().parts.rows[1];
    // Tap at several heights of the row.
    for (std::int32_t y = row.top; y < row.bottom; y += 4) {
      TapTwice(fixture, {.x = 120, .y = y}, second);
      ASSERT_EQ(fixture.viewer->ShownMenuTitle(), "Clear all history?") << y << "\n" << fixture.AllLines();
      fixture.TouchBack();
      fixture.Settle();
      ASSERT_EQ(fixture.viewer->ShownMenuTitle(), "Manage statistics");
      ASSERT_NE(fixture.viewer->ShownMenuText(1).value, "Cleared") << y;
    }
  }
}

TEST(EarlyPresses, TwoTapsOnBackLeaveTheMenuOneListAtATime) {
  for (const Second second : kBoth) {
    TouchFixture fixture;
    fixture.Book("book", {Short(12)});
    fixture.Start();
    fixture.Settle();
    fixture.Go(Button::kDown);
    ASSERT_EQ(fixture.Where(), "chapter 1 at 9+0");
    const Pixel back = BackOf(fixture);
    OpenLists(fixture, {"Sleep screen"});
    TapTwice(fixture, back, second);
    ASSERT_TRUE(fixture.viewer->MenuOpen());
    EXPECT_EQ(fixture.viewer->ShownMenuTitle(), "Menu");
    // From the top list, the first tap on Back returns to the page. The second
    // tap must not turn that page, although it lands where a tap shows the
    // previous page.
    TapTwice(fixture, back, second);
    EXPECT_FALSE(fixture.viewer->MenuOpen());
    EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
    Tap(fixture, back);
    EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  }
}

TEST(EarlyPresses, TwoTapsOnTheWayBackFromTheEndOfTheBookLeaveItsLastPageShown) {
  for (const Second second : kBoth) {
    TouchFixture fixture;
    fixture.Book("book", {Short(12)});
    fixture.Start();
    fixture.Settle();
    fixture.Go(Button::kDown);
    fixture.Go(Button::kDown);
    ASSERT_TRUE(fixture.viewer->MenuOpen()) << fixture.AllLines();
    // On the last page, a tap at this row's place requests the next page, which
    // would show the end of the book again.
    TapTwice(fixture, RowOf(fixture, ItemOf(fixture, "Back to the last page")), second);
    EXPECT_FALSE(fixture.viewer->MenuOpen()) << fixture.AllLines();
    EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
  }
}

TEST(EarlyPresses, ATapBeforeTheMenuReplacesTheEndOfTheBookChoosesNothing) {
  for (const bool bezel : {false, true}) {
    for (const Second second : kBoth) {
      TouchFixture fixture;
      fixture.Book("book", {Short(12)});
      fixture.Start();
      fixture.Settle();
      OpenLists(fixture, {});
      const Pixel item = RowOf(fixture, 0);
      fixture.Go(Button::kBack);
      fixture.Go(Button::kDown);
      fixture.Go(Button::kDown);
      ASSERT_TRUE(fixture.viewer->ShownMenuTitle().starts_with("End of ")) << fixture.AllLines();
      if (bezel) {
        fixture.Touch(0, 0, bn::core::InputEventKind::kBezelTap);
      } else {
        fixture.SwipeDown();
      }
      if (second == Second::kInTheRefresh) {
        fixture.TickUntilRefreshing();
      }
      fixture.TouchAt(item.x, item.y);
      fixture.Settle();
      ASSERT_TRUE(fixture.viewer->MenuOpen());
      EXPECT_FALSE(fixture.viewer->TextOpen());
      EXPECT_EQ(fixture.viewer->ShownMenuTitle(), "Menu") << bezel << "\n" << fixture.AllLines();
    }
  }
}

TEST(EarlyPresses, TwoTapsOnTextOpenItsPageAndSetNothing) {
  for (const Second second : kBoth) {
    TouchFixture fixture;
    fixture.Book("book", {Short(12)});
    fixture.Start();
    fixture.Settle();
    OpenLists(fixture, {});
    TapTwice(fixture, RowOf(fixture, ItemOf(fixture, "Text")), second);
    ASSERT_TRUE(fixture.viewer->TextOpen());
    EXPECT_EQ(fixture.viewer->ShownMenuText(0).value, "Serif");
    EXPECT_EQ(fixture.viewer->ShownMenuText(1).value, "Large");
    EXPECT_EQ(fixture.viewer->ShownMenuText(2).value, "Left");
  }
}

TEST(EarlyPresses, TwoTapsOnTheLightsSwitchSwitchItOnceAndTurnNoPage) {
  for (const Second second : kBoth) {
    bn::test::FakeLight light;
    light.Set(bn::core::LightAt(60));
    TouchFixture fixture;
    fixture.light = &light;
    fixture.Book("book", {Short(12)});
    fixture.Start();
    fixture.Settle();
    OpenLists(fixture, {});
    // The switch closes the menu. On the page, a tap in its place shows the next
    // page.
    TapTwice(fixture, LightSwitchOf(fixture), second);
    EXPECT_FALSE(fixture.viewer->MenuOpen());
    EXPECT_EQ(light.level, 0U);
    EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0") << fixture.AllLines();
  }
}

TEST(EarlyPresses, TwoTapsOnLibraryShowTheLibraryAndTwoOnABookShowItsFirstPage) {
  for (const Second second : kBoth) {
    TouchFixture fixture;
    fixture.Book("a", {LongChapter()});
    fixture.Book("b", {LongChapter()});
    fixture.Start();
    fixture.Settle();
    OpenLists(fixture, {});
    // In the library, the Stats tab appears in the place of Library.
    TapTwice(fixture, LibraryOf(fixture), second);
    ASSERT_NE(fixture.switcher->Library(), nullptr) << fixture.AllLines();
    EXPECT_EQ(fixture.viewer->BookName(), "a.epub");
    TapTwice(fixture, RowOf(fixture, 1), second);
    ASSERT_EQ(fixture.switcher->Library(), nullptr);
    EXPECT_EQ(fixture.viewer->BookName(), "b.epub");
    EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0") << fixture.AllLines();
  }
}

TEST(EarlyPresses, ATapAfterBackOnAPageChoosesNoBookInTheLibrary) {
  for (const Second second : kBoth) {
    TouchFixture fixture;
    fixture.Book("a", {LongChapter()});
    fixture.Book("b", {LongChapter()});
    fixture.Start();
    fixture.Settle();
    fixture.Go(Button::kBack);
    ASSERT_NE(fixture.switcher->Library(), nullptr);
    const Pixel other = RowOf(fixture, 1);
    fixture.Go(Button::kBack);
    ASSERT_EQ(fixture.switcher->Library(), nullptr);
    fixture.Press(Button::kBack);
    if (second == Second::kInTheRefresh) {
      fixture.TickUntilRefreshing();
    }
    fixture.TouchAt(other.x, other.y);
    fixture.Settle();
    EXPECT_NE(fixture.switcher->Library(), nullptr) << fixture.AllLines();
    EXPECT_EQ(fixture.viewer->BookName(), "a.epub");
  }
}

// Returns a pixel of the Settings tab, the middle one of the library's three
// tabs.
Pixel SettingsTab(const Fixture& fixture) { return {.x = fixture.viewer->PageWidth() / 2, .y = 1}; }

TEST(EarlyPresses, TwoTapsOnATabShowItsScreenAndTwoOnASettingChangeNothing) {
  for (const Second second : kBoth) {
    TouchFixture fixture;
    fixture.openFirst = false;
    fixture.Book("a", {LongChapter()});
    fixture.Book("b", {LongChapter()});
    fixture.Start();
    fixture.Settle();
    ASSERT_NE(fixture.switcher->Library(), nullptr);
    TapTwice(fixture, SettingsTab(fixture), second);
    ASSERT_NE(fixture.switcher->Settings(), nullptr);
    EXPECT_EQ(fixture.switcher->Settings()->Menu().Title(), "Settings");
    const auto chosen = fixture.switcher->Device().SleepScreenChosen();
    for (std::int32_t y = RowOf(fixture, 0).y; y < 400; y += 20) {
      TapTwice(fixture, RowOf(fixture, 0), second);
      ASSERT_NE(fixture.switcher->Settings(), nullptr);
      ASSERT_EQ(fixture.switcher->Settings()->Menu().Title(), "Sleep screen");
      // When the list closes, the Library tab appears in the place of Back.
      TapTwice(fixture, BackOf(fixture), second);
      ASSERT_NE(fixture.switcher->Settings(), nullptr);
      ASSERT_EQ(fixture.switcher->Settings()->Menu().Title(), "Settings") << "the second tap went on to another tab";
    }
    EXPECT_EQ(fixture.switcher->Device().SleepScreenChosen(), chosen);
  }
}

TEST(EarlyPresses, ATapAfterAButtonThatTurnsThePageOfAListWaitsForThatPage) {
  for (const Second second : kBoth) {
    TouchFixture fixture;
    fixture.openFirst = false;
    for (int book = 10; book < 40; ++book) {
      fixture.Book(std::to_string(book), {Short(2)});
    }
    fixture.Start();
    fixture.Settle();
    ASSERT_NE(fixture.switcher->Library(), nullptr);
    const Pixel row = RowOf(fixture, 1);
    fixture.Press(Button::kDown);
    if (second == Second::kInTheRefresh) {
      fixture.TickUntilRefreshing();
    }
    fixture.TouchAt(row.x, row.y);
    fixture.Settle();
    ASSERT_NE(fixture.switcher->Library(), nullptr) << "the tap chose " << fixture.viewer->BookName();
    EXPECT_NE(fixture.switcher->Library()->Spots().first, 0U);
  }
}

TEST(EarlyPresses, AChosenEntryStaysOnItsPageWhateverTurnsComeBeforeIt) {
  for (const std::vector<Button>& turns :
       {std::vector<Button>{Button::kDown, Button::kDown, Button::kDown}, std::vector<Button>{Button::kUp},
        std::vector<Button>{Button::kLeft}, std::vector<Button>{Button::kRight}}) {
    for (const Second second : kBoth) {
      Fixture fixture;
      OpenThreeChapters(fixture);
      ASSERT_TRUE(fixture.Choose({"Contents"}, true));
      fixture.Go(Button::kDown);
      fixture.Press(Button::kConfirm);
      if (second == Second::kInTheRefresh) {
        fixture.TickUntilRefreshing();
      }
      for (const Button turn : turns) {
        fixture.Press(turn);
      }
      fixture.Settle();
      EXPECT_FALSE(fixture.viewer->MenuOpen());
      EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0") << fixture.AllLines();
      // Once the panel shows the page, a button turns it.
      fixture.Go(Button::kDown);
      EXPECT_NE(fixture.Where(), "chapter 2 at 0+0");
    }
  }
}

TEST(EarlyPresses, AChosenEntryStaysOnItsPageWhateverTurnsComeAfterTheNoteThatItIsBeingPrepared) {
  // The panel shows the note, but not the page, so the viewer still ignores page
  // turns.
  for (const Button turn : {Button::kDown, Button::kUp, Button::kLeft, Button::kRight}) {
    std::vector<bn::test::BookFile> files = bn::test::BookOfChapters(4, 20);
    bn::test::AddContents(files, {{.label = "third", .target = "text/c2.xhtml"}});
    Fixture fixture;
    fixture.storage.Put("/books/book.epub", bn::test::Epub(files));
    fixture.EpubBook("book", "/books/book.epub", 4, 20, {0, 1, 3});
    fixture.Start();
    fixture.Settle();
    ASSERT_TRUE(fixture.Choose({"Contents"}, true)) << fixture.AllLines();
    const std::size_t refreshes = fixture.display.Count(Op::kRefresh);
    // With this step, enough time passes for the viewer to show its note about
    // the import.
    fixture.clock.step = 100'000;
    fixture.Press(Button::kConfirm);
    for (int turns = 0;
         turns < 3000 && (fixture.display.Count(Op::kRefresh) == refreshes || fixture.planes.LastShow().shownAtUs == 0);
         ++turns) {
      fixture.display.busy = false;
      fixture.switcher->Tick();
    }
    ASSERT_TRUE(fixture.viewer->Importing()) << fixture.AllLines();
    fixture.Press(turn);
    fixture.Press(turn);
    fixture.clock.step = 10;
    fixture.Settle();
    EXPECT_EQ(fixture.Where(), "chapter 3 at 0+0") << fixture.AllLines();
  }
}

TEST(EarlyPresses, AChosenBookStaysOnItsPageWhateverTurnsComeBeforeIt) {
  Fixture fixture;
  fixture.openFirst = false;
  fixture.Book("a", {LongChapter()});
  fixture.Book("b", {LongChapter()});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  fixture.Press(Button::kConfirm);
  fixture.Press(Button::kDown);
  fixture.Press(Button::kDown);
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->BookName(), "b.epub");
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0") << fixture.AllLines();
}

TEST(EarlyPresses, ABookOpensAtThePageItWasLeftAtWhateverTurnsComeBeforeIt) {
  // The switcher opens the book that the settings name, or otherwise the first
  // book in the folder. To find that book, it may list the folder over several
  // turns.
  enum class Finds : std::uint8_t { kInTheSettings, kInOneTurn, kInSeveralTurns };
  for (const Finds finds : {Finds::kInTheSettings, Finds::kInOneTurn, Finds::kInSeveralTurns}) {
    Fixture fixture;
    OpenThreeChapters(fixture);
    const std::string page = fixture.Where();
    ASSERT_NE(page, "chapter 1 at 0+0");
    fixture.viewer->Sleep();
    fixture.Settle();
    ASSERT_EQ(fixture.viewer->CurrentState(), BookViewer::State::kAsleep);
    if (finds != Finds::kInTheSettings) {
      ASSERT_EQ(fixture.storage.Remove(bn::reader::kSettingsPath), bn::core::StorageStatus::kOk);
    }
    const std::uint64_t step = fixture.clock.step;
    if (finds == Finds::kInSeveralTurns) {
      fixture.clock.step = BookViewer::kSliceUs;
    }
    fixture.Start();
    fixture.clock.step = step;
    ASSERT_EQ(fixture.viewer->BookName().empty(), finds == Finds::kInSeveralTurns);
    fixture.Press(Button::kDown);
    fixture.switcher->Tick();
    fixture.Press(Button::kRight);
    fixture.TickUntilRefreshing();
    fixture.Press(Button::kDown);
    fixture.Settle();
    EXPECT_EQ(fixture.Where(), page) << fixture.AllLines();
    EXPECT_EQ(fixture.viewer->Shown(), 1U);
    fixture.Go(Button::kUp);
    EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  }
}

TEST(EarlyPresses, ConfirmBeforeAChosenPageOpensTheMenuAndTheTurnsAfterItMoveTheMark) {
  Fixture fixture;
  OpenThreeChapters(fixture);
  ASSERT_TRUE(fixture.Choose({"Contents"}, true));
  fixture.Go(Button::kDown);
  fixture.Press(Button::kConfirm);
  fixture.Press(Button::kDown);
  fixture.Press(Button::kConfirm);
  fixture.Press(Button::kDown);
  fixture.Press(Button::kDown);
  fixture.Settle();
  ASSERT_TRUE(fixture.viewer->MenuOpen()) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->ShownMenuTitle(), "Menu");
  EXPECT_EQ(fixture.viewer->ShownMenuMark(), 2U);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
}

TEST(EarlyPresses, ATurnDuringTheGraysOfAChosenPageCounts) {
  Fixture fixture;
  OpenThreeChapters(fixture);
  ASSERT_TRUE(fixture.Choose({"Contents"}, true));
  fixture.Go(Button::kDown);
  fixture.Press(Button::kConfirm);
  TickUntilTheGrays(fixture);
  fixture.Press(Button::kUp);
  fixture.Settle();
  // The viewer shows the page before the chosen one, and not the page from which
  // the reader opened the menu.
  EXPECT_TRUE(fixture.Where().starts_with("chapter 1 at ")) << fixture.Where();
  EXPECT_NE(fixture.Where(), "chapter 1 at 9+0");
}

TEST(EarlyPresses, ATapDuringTheGraysOfAListOrAPageCounts) {
  TouchFixture fixture;
  OpenThreeChapters(fixture);
  OpenLists(fixture, {"Contents"});
  const Pixel entry = RowOf(fixture, 1);
  fixture.TouchBack();
  fixture.Settle();
  const Pixel contents = RowOf(fixture, ItemOf(fixture, "Contents"));
  fixture.TouchAt(contents.x, contents.y);
  TickUntilTheGrays(fixture);
  fixture.TouchAt(entry.x, entry.y);
  TickUntilTheGrays(fixture);
  EXPECT_FALSE(fixture.viewer->MenuOpen()) << fixture.AllLines();
  fixture.TouchAt(200, 200);
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 2 at 9+0") << fixture.AllLines();
}

TEST(EarlyPresses, QuickPressesAndTapsStillTurnAPageEach) {
  for (const bool taps : {false, true}) {
    for (const Second second : kBoth) {
      TouchFixture fixture;
      fixture.Book("book", {Short(60)});
      fixture.Start();
      fixture.Settle();
      for (int turn = 0; turn < 3; ++turn) {
        if (taps) {
          fixture.TouchAt(200, 200);
        } else {
          fixture.Press(Button::kDown);
        }
        if (second == Second::kInTheRefresh) {
          fixture.TickUntilRefreshing();
        }
      }
      fixture.Settle();
      EXPECT_EQ(fixture.Where(), "chapter 1 at 27+0") << fixture.AllLines();
    }
  }
}

TEST(EarlyPresses, PressesDuringTheImportOfTheNextChapterStillTurnAPageEach) {
  Fixture fixture;
  // Each chapter has one page, and only the first chapter is imported.
  fixture.EpubBook("book", "/books/book.epub", 4, 5, {0});
  fixture.Start();
  fixture.Settle();
  fixture.Press(Button::kDown);
  for (int turn = 0; turn < 1000 && !fixture.viewer->Importing(); ++turn) {
    fixture.display.busy = false;
    fixture.switcher->Tick();
  }
  ASSERT_TRUE(fixture.viewer->Importing());
  fixture.Press(Button::kDown);
  fixture.Press(Button::kDown);
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 4 at 0+0") << fixture.AllLines();
}

TEST(EarlyPresses, AnIgnoredTapLeavesTheGraysOfTheListAlone) {
  TouchFixture fixture;
  OpenThreeChapters(fixture);
  OpenLists(fixture, {});
  const Pixel item = RowOf(fixture, ItemOf(fixture, "Contents"));
  const auto shown = [&fixture, item](bool twice) {
    fixture.TouchAt(item.x, item.y);
    fixture.TickUntilRefreshing();
    if (twice) {
      fixture.TouchAt(item.x, item.y);
    }
    fixture.Settle();
    EXPECT_EQ(fixture.viewer->ShownMenuTitle(), "Contents");
    EXPECT_TRUE(fixture.viewer->GrayShown());
    std::vector<std::uint8_t> levels = fixture.display.shownLevels;
    fixture.TouchBack();
    fixture.Settle();
    return levels;
  };
  EXPECT_EQ(shown(false), shown(true));
}

TEST(EarlyPresses, ATapThatStartsAFailedPanelIsNotFollowedByAChoiceOnTheListItShows) {
  TouchFixture fixture;
  fixture.openFirst = false;
  fixture.Book("a", {LongChapter()});
  fixture.Start();
  fixture.Settle();
  ASSERT_NE(fixture.switcher->Library(), nullptr);
  const Pixel row = RowOf(fixture, 0);
  fixture.display.failWrites = true;
  fixture.Press(Button::kRight);  // Opens the settings, which the panel fails to show.
  for (int turn = 0; turn < 1000; ++turn) {
    fixture.display.busy = false;
    fixture.switcher->Tick();
  }
  ASSERT_NE(fixture.switcher->Settings(), nullptr);
  fixture.display.failWrites = false;
  TapTwice(fixture, row, Second::kBeforeATurn);
  ASSERT_NE(fixture.switcher->Settings(), nullptr);
  EXPECT_EQ(fixture.switcher->Settings()->Menu().Title(), "Settings");
  TapTwice(fixture, row, Second::kInTheRefresh);
  EXPECT_EQ(fixture.switcher->Settings()->Menu().Title(), "Sleep screen");
}

// Makes random presses, and then checks that a tap and a button still turn the
// page. They would not if a screen waited for a picture that the panel never
// shows.
TEST(EarlyPresses, ATapAndAButtonStillTurnThePageAfterAnyPresses) {
  // NOLINTNEXTLINE(bugprone-random-generator-seed): the same presses every run, so that a failure can be found again.
  std::mt19937 random(20261230);
  const auto draw = [&random](std::size_t below) -> std::size_t { return random() % below; };
  constexpr std::array kButtons = {Button::kUp,    Button::kDown,    Button::kLeft,
                                   Button::kRight, Button::kConfirm, Button::kBack};
  for (int round = 0; round < 60; ++round) {
    Fixture fixture;
    fixture.buttonRow = round % 2 == 0;
    fixture.EpubBook("a", "/books/a.epub", 3, 30, {0, 2});
    fixture.EpubBook("b", "/books/b.epub", 2, 30, {0});
    fixture.Start();
    for (int press = 0; press < 40; ++press) {
      const std::size_t kind = draw(8);
      if (kind < 3) {
        fixture.Press(kButtons.at(draw(kButtons.size())));
      } else if (kind < 6) {
        const std::size_t x = draw(240);
        const std::size_t y = draw(400);
        fixture.TouchAt(static_cast<std::int32_t>(x), static_cast<std::int32_t>(y));
      } else if (kind == 6) {
        fixture.SwipeDown();
      } else {
        fixture.Settle();
      }
      const std::size_t turns = draw(12);
      for (std::size_t turn = 0; turn < turns; ++turn) {
        fixture.display.busy = fixture.display.busy && draw(3) != 0;
        fixture.switcher->Tick();
      }
      if (fixture.viewer->CurrentState() != BookViewer::State::kReady) {
        break;  // A random press chose Sleep.
      }
    }
    if (fixture.viewer->CurrentState() != BookViewer::State::kReady) {
      continue;
    }
    fixture.Settle();
    // Return to a page of the book with the buttons.
    for (int back = 0; back < 8 && (fixture.switcher->Library() != nullptr || fixture.switcher->Settings() != nullptr ||
                                    fixture.viewer->MenuOpen());
         ++back) {
      fixture.Go(Button::kBack);
    }
    ASSERT_EQ(fixture.switcher->Library(), nullptr);
    // Go to the first chapter, where every page has a next page.
    for (int left = 0; left < 4; ++left) {
      fixture.Go(Button::kLeft);
    }
    const std::string first = fixture.Where();
    ASSERT_TRUE(first.starts_with("chapter 1 at ")) << "round " << round << "\n" << fixture.AllLines();
    Tap(fixture, {.x = 200, .y = 200});
    const std::string second = fixture.Where();
    ASSERT_NE(second, first) << "round " << round << ": a tap turned no page\n" << fixture.AllLines();
    fixture.Go(Button::kDown);
    ASSERT_NE(fixture.Where(), second) << "round " << round << ": Down turned no page\n" << fixture.AllLines();
  }
}

}  // namespace
