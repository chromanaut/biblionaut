#include "reader/shell.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <string>

#include "core/byte_map.h"
#include "core/input.h"
#include "display_fakes.h"
#include "epub/memory_budget.h"
#include "reader/book_viewer.h"
#include "reader/screen.h"
#include "viewer_fixture.h"

namespace {

using bn::core::Button;
using bn::core::InputEventKind;
using bn::reader::BookViewer;
using bn::reader::Screen;
using bn::reader::Shell;
using bn::test::viewer::Fixture;
using bn::test::viewer::kMargin;
using bn::test::viewer::LongChapter;
using Op = bn::test::FakeDisplay::Op;

// Runs turns of the loop until `shell` has nothing more to do. Through each
// turn, the shell must answer the application as the book viewer, which has the
// panel, would.
void Settle(Fixture& fixture, Shell& shell) {
  const Screen& screen = shell;
  const BookViewer& book = shell.Book();
  int quiet = 0;
  for (int turn = 0; turn < 200000 && quiet <= 5; ++turn) {
    fixture.display.busy = false;
    shell.Tick();
    ASSERT_EQ(screen.Resting(), book.Resting());
    ASSERT_EQ(screen.WorkWaiting(), book.WorkWaiting());
    ASSERT_EQ(screen.Idle(), book.Idle());
    ASSERT_EQ(screen.SleepAfterUs(), book.SleepAfterUs());
    quiet = !fixture.display.busy && !shell.WorkWaiting() ? quiet + 1 : 0;
  }
  ASSERT_GT(quiet, 5) << "never settled";
}

TEST(Shell, GivesTheBookViewerThePanelAndWhateverTheApplicationSendsTheScreen) {
  Fixture fixture;
  fixture.Book("book", {LongChapter()});
  bn::core::MemoryByteMap map(fixture.image);
  Shell shell(fixture.planes, fixture.clock, fixture.storage, fixture.stream, map, "en", kMargin,
              bn::epub::kBudgetWithoutPsram);
  EXPECT_EQ(shell.Book().Margin(), kMargin);
  EXPECT_EQ(shell.WantsLightSleep(), shell.Book().WantsLightSleep());
  EXPECT_EQ(shell.SleepAfterUs(), shell.Book().SleepAfterUs());

  shell.OpenFirstIfMissing();
  shell.Start();
  EXPECT_EQ(shell.Book().CurrentState(), BookViewer::State::kReady);
  Settle(fixture, shell);
  const std::size_t shown = shell.Book().Shown();
  EXPECT_GE(shown, 1u);

  shell.OnInput({.timeUs = fixture.clock.now, .button = Button::kDown, .kind = InputEventKind::kPress});
  shell.OnInput({.timeUs = fixture.clock.now, .button = Button::kDown, .kind = InputEventKind::kRelease});
  Settle(fixture, shell);
  EXPECT_EQ(shell.Book().Shown(), shown + 1);

  EXPECT_FALSE(shell.Resting());
  shell.Sleep();
  Settle(fixture, shell);
  EXPECT_TRUE(shell.Resting());
  EXPECT_EQ(fixture.display.Count(Op::kSleep), 1u);
}

TEST(Shell, BackFromBooksRestoresTheShownPageAndSavesItsPendingPlace) {
  Fixture fixture;
  fixture.drawAhead = true;
  fixture.Book("book", {LongChapter()});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  const auto shown = fixture.Where();
  fixture.Go(Button::kConfirm);
  fixture.Go(Button::kUp);
  fixture.Go(Button::kConfirm);
  ASSERT_NE(fixture.shell->Library(), nullptr);
  EXPECT_EQ(fixture.shell->SleepAfterUs(), BookViewer::kSleepAfterUs);
  EXPECT_EQ(fixture.LeftAt("book"), shown);
  fixture.Go(Button::kBack);
  EXPECT_EQ(fixture.shell->Library(), nullptr);
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.Where(), shown);
  fixture.Go(Button::kDown);
  EXPECT_NE(fixture.Where(), shown);
}

TEST(Shell, QueuedChoiceGoesToTheLibraryAndSleepWaitsForItsRefresh) {
  Fixture fixture;
  fixture.Book("a", {LongChapter()});
  fixture.Book("b", {LongChapter()});
  fixture.Start();
  fixture.Settle();
  fixture.Press(Button::kConfirm);
  fixture.Press(Button::kUp);
  fixture.Press(Button::kConfirm);
  fixture.Press(Button::kDown);
  fixture.Press(Button::kConfirm);
  fixture.Settle();
  EXPECT_EQ(fixture.BookPlace(), 1U);
  ASSERT_TRUE(fixture.Choose({"Books"}, true));
  ASSERT_NE(fixture.shell->Library(), nullptr);
  fixture.Press(Button::kUp);
  fixture.TickUntilRefreshing();
  fixture.shell->Sleep();
  EXPECT_FALSE(fixture.shell->Resting());
  fixture.Settle();
  EXPECT_TRUE(fixture.shell->Resting());
  EXPECT_EQ(fixture.display.Count(Op::kSleep), 1U);
}

TEST(Shell, StartsInTheLibraryThenResumesTheFirstBookEvenAtIndexZero) {
  Fixture fixture;
  fixture.openFirst = false;
  fixture.Book("a", {LongChapter()});
  fixture.Book("b", {LongChapter()});
  fixture.Start();
  fixture.Settle();
  ASSERT_NE(fixture.shell->Library(), nullptr);
  EXPECT_FALSE(fixture.viewer->HasPage());
  fixture.Go(Button::kBack);
  ASSERT_NE(fixture.shell->Library(), nullptr);
  fixture.Go(Button::kConfirm);
  ASSERT_EQ(fixture.shell->Library(), nullptr);
  ASSERT_TRUE(fixture.viewer->HasPage());
  fixture.Go(Button::kDown);
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  const auto place = fixture.Where();
  fixture.StartAgain();
  EXPECT_EQ(fixture.shell->Library(), nullptr);
  EXPECT_EQ(fixture.BookPlace(), 0U);
  EXPECT_EQ(fixture.Where(), place);
}

TEST(Shell, OpensTheSavedBookAndMarksItInTheLibraryFarPastTheFirstPage) {
  Fixture fixture;
  fixture.openFirst = false;
  // A hundred books, the last of which is the one read.
  for (int book = 100; book < 199; ++book) {
    fixture.storage.Put(Fixture::EpubOf("book " + std::to_string(book)), {1});
  }
  fixture.Book("book 199", {LongChapter()});
  fixture.Start();
  fixture.Settle();
  ASSERT_NE(fixture.shell->Library(), nullptr);
  fixture.Go(Button::kUp);
  fixture.Go(Button::kConfirm);
  ASSERT_TRUE(fixture.viewer->HasPage()) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->BookName(), "book 199.epub");
  fixture.Go(Button::kDown);
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  const auto place = fixture.Where();

  fixture.StartAgain();
  EXPECT_EQ(fixture.shell->Library(), nullptr);
  EXPECT_EQ(fixture.viewer->BookName(), "book 199.epub");
  EXPECT_EQ(fixture.Where(), place);
  ASSERT_TRUE(fixture.Choose({"Books"}, true));
  ASSERT_NE(fixture.shell->Library(), nullptr);
  EXPECT_EQ(fixture.shell->Library()->List().Mark(), 99U);
  EXPECT_EQ(fixture.shell->Library()->List().Source().MenuTextAt(0, 99).label, "book 199");
}

TEST(Shell, ShowsTheBooksFoundOnRetryAndWaitsForAnExplicitChoice) {
  Fixture fixture;
  fixture.openFirst = false;
  fixture.Start();
  fixture.Settle();
  ASSERT_NE(fixture.shell->Library(), nullptr);
  fixture.Book("a", {LongChapter()});
  fixture.Book("b", {LongChapter()});
  fixture.Go(Button::kConfirm);
  ASSERT_NE(fixture.shell->Library(), nullptr);
  EXPECT_FALSE(fixture.viewer->HasPage());
  fixture.Go(Button::kDown);
  fixture.Go(Button::kConfirm);
  EXPECT_EQ(fixture.BookPlace(), 1U);
  EXPECT_TRUE(fixture.viewer->HasPage());
}

TEST(Shell, ATouchThatChoosesTheFirstBookAlsoEnablesBackInTheMenu) {
  Fixture fixture;
  fixture.openFirst = false;
  fixture.Book("book", {LongChapter()});
  fixture.Start();
  fixture.Settle();
  ASSERT_NE(fixture.shell->Library(), nullptr);
  fixture.TouchItem(0);
  fixture.Settle();
  ASSERT_TRUE(fixture.viewer->HasPage());
  fixture.Go(Button::kConfirm);
  EXPECT_TRUE(fixture.viewer->ShownMenuSpots().parts.back);
}

}  // namespace
