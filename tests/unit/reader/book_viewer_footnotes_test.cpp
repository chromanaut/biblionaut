#include <gtest/gtest.h>

#include <cstddef>
#include <string>

#include "core/input.h"
#include "epub/bundle.h"
#include "reader/book_viewer.h"
#include "test_books.h"
#include "viewer_fixture.h"

namespace {

using bn::core::Button;
using bn::reader::BookViewer;
using bn::test::viewer::Fixture;

void Open(Fixture& fixture, const std::string& text, const std::string& notes, bool linear = true) {
  auto files = bn::test::BookOfChapters(2, 0);
  for (auto& file : files) {
    if (!linear && file.name.ends_with(".opf")) {
      file.contents.insert(file.contents.find("idref=\"c1\""), "linear='no' ");
    }
    if (file.name.ends_with(".xhtml")) {
      file.contents.insert(file.contents.find("</body>"), file.name.ends_with("c0.xhtml") ? text : notes);
    }
  }
  fixture.storage.Put("/books/book.epub", bn::test::Epub(files));
  fixture.EpubBook("book", "/books/book.epub", 2, 0, {0});
  fixture.Start();
  fixture.Settle();
}

TEST(BookViewer, ImportsOnlyWhenAskedAndShowsJustTheReferencedFootnote) {
  Fixture fixture;
  fixture.giveUpMemory = true;
  Open(fixture, "<p>xx<span style='vertical-align:super'><a href='c1.xhtml#n'>7</a></span></p>",
       "<p>xx</p><aside role='doc-footnote' id='n'><p>xxx</p></aside><p>xxxx</p>");
  ASSERT_EQ(fixture.StateOf("book", 1), bn::epub::ChapterState::kNotImported);
  const auto shown = fixture.viewer->Shown();
  ASSERT_TRUE(fixture.Choose({"Footnote 7"})) << fixture.AllLines();
  EXPECT_TRUE(fixture.Said("book: footnote in chapter 2 at 1+0")) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->Glyphs().size(), 3U);
  EXPECT_EQ(fixture.viewer->Shown(), shown);
  fixture.Wait(BookViewer::kSaveAfterUs + 20000);
  EXPECT_EQ(fixture.LeftAt("book"), "chapter 1 at 0+0");
  fixture.Go(Button::kBack);
  EXPECT_EQ(fixture.viewer->Shown(), shown + 1);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
}

TEST(BookViewer, RestoresEveryPixelAfterMenusAndFootnotes) {
  Fixture fixture;
  fixture.drawAhead = true;
  Open(fixture, "<p>xx<sup><a href='c1.xhtml#n'>7</a></sup></p>", "<p id='n' role='doc-footnote'>xxxxxx</p>");
  fixture.viewer->UseFastChapters(true);
  const auto page = fixture.display.shownLevels;
  for (int i = 0; i < 2; ++i) {
    fixture.Go(Button::kConfirm);
    ASSERT_TRUE(fixture.viewer->MenuOpen());
    ASSERT_NE(fixture.display.shownLevels, page);
    fixture.Go(Button::kBack);
    EXPECT_EQ(fixture.display.shownLevels, page);
    ASSERT_TRUE(fixture.Choose({"Footnote 7"}));
    ASSERT_NE(fixture.display.shownLevels, page);
    fixture.Go(Button::kBack);
    EXPECT_EQ(fixture.display.shownLevels, page);
  }
}

TEST(BookViewer, OffersTheReferencesOnTheDisplayedPageEvenAfterDrawingAhead) {
  Fixture fixture;
  fixture.drawAhead = true;
  fixture.pageChrome = true;
  std::string text =
      "<p>xx<a role='doc-noteref' href='#n'><sup>*1</sup></a></p>"
      "<p>xx<sup><a href='c1.xhtml#n'>*</a></sup></p>";
  for (int i = 0; i < 20; ++i) {
    text += "<p>xx</p>";
  }
  Open(fixture, text + "<p id='n' role='doc-footnote'>xx</p>", "<ol><li><a id='n' href='c0.xhtml'>*</a> xxx</li></ol>");
  fixture.SwipeDown();
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->ShownMenuLabel(0), "Footnotes");
  fixture.TouchItem(0);
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->ShownMenuCount(), 2U);
  EXPECT_EQ(fixture.viewer->ShownMenuLabel(0), "Footnote *1");
  EXPECT_EQ(fixture.viewer->ShownMenuLabel(1), "Footnote *");
  fixture.TouchItem(0);
  fixture.Settle();
  EXPECT_TRUE(fixture.Said("book: footnote in chapter 1 at 22+0")) << fixture.AllLines();
  fixture.Touch(600, 500);
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  ASSERT_TRUE(fixture.Choose({"Footnotes"}, true));
  fixture.Go(Button::kDown);
  fixture.Go(Button::kConfirm);
  EXPECT_TRUE(fixture.Said("book: footnote in chapter 2 at 0+0")) << fixture.AllLines();
  fixture.Go(Button::kConfirm);
  fixture.Go(Button::kDown);
  fixture.Go(Button::kConfirm);
  EXPECT_FALSE(fixture.viewer->ShownMenuLabel(0).starts_with("Footnote"));
}

TEST(BookViewer, GroupsFiveReferencesUnderOneMenuItemInReadingOrder) {
  Fixture fixture;
  std::string text = "<p>";
  std::string notes;
  for (int number = 8; number <= 12; ++number) {
    const auto marker = std::to_string(number);
    text.append("xx<sup><a href='c1.xhtml#n").append(marker).append("'>").append(marker).append("</a></sup> ");
    notes += "<p id='n" + marker + "'>xx</p>";
  }
  Open(fixture, text + "</p>", notes);
  fixture.Go(Button::kConfirm);
  ASSERT_EQ(fixture.viewer->ShownMenuLabel(0), "Footnotes");
  EXPECT_FALSE(fixture.viewer->ShownMenuLabel(1).starts_with("Footnote"));
  fixture.Go(Button::kConfirm);
  ASSERT_EQ(fixture.viewer->ShownMenuCount(), 5U);
  for (std::size_t i = 0; i < 5; ++i) {
    EXPECT_EQ(fixture.viewer->ShownMenuLabel(i), "Footnote " + std::to_string(8 + i));
  }
  fixture.Go(Button::kUp);
  fixture.Go(Button::kConfirm);
  EXPECT_TRUE(fixture.Said("book: footnote in chapter 2 at 4+0")) << fixture.AllLines();
  fixture.Go(Button::kBack);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
}

TEST(BookViewer, FollowsNestedFootnotesAndRestoresEachPage) {
  Fixture fixture;
  fixture.giveUpMemory = true;
  Open(fixture, "<p>xx<sup><a href='c1.xhtml#endnote_text_5'>5</a></sup></p>",
       "<p id='endnote_text_5'>xx</p>"
       "<p>xx<sup><a id='footnote_reference_1' href='#footnote_number_1'>a</a></sup>"
       " xx<sup><a href='#footnote_number_2'>b</a></sup></p>"
       "<p><sup><a id='footnote_number_1' href='#footnote_reference_1'>a</a></sup> xx</p>"
       "<p id='footnote_number_2'>xxx<sup><a href='#endnote_text_5'>5</a></sup></p>"
       "<p id='endnote_text_6'>xxxx</p>");
  const auto book = fixture.display.shownLevels;
  ASSERT_TRUE(fixture.Choose({"Footnote 5"}));
  const auto parent = fixture.display.shownLevels;
  fixture.SwipeDown();
  fixture.Settle();
  ASSERT_TRUE(fixture.viewer->MenuOpen());
  ASSERT_EQ(fixture.viewer->ShownMenuCount(), 2U);
  EXPECT_EQ(fixture.viewer->ShownMenuLabel(0), "Footnote a");
  EXPECT_EQ(fixture.viewer->ShownMenuLabel(1), "Footnote b");
  fixture.Go(Button::kBack);
  EXPECT_EQ(fixture.display.shownLevels, parent);
  for (const auto* label : {"Footnote a", "Footnote b"}) {
    ASSERT_TRUE(fixture.Choose({label}));
    EXPECT_NE(fixture.display.shownLevels, parent);
    // Neither the raised return link nor the link back to the parent note opens
    // a menu.
    fixture.Go(Button::kConfirm);
    EXPECT_FALSE(fixture.viewer->MenuOpen());
    EXPECT_EQ(fixture.display.shownLevels, parent);
  }
  fixture.Go(Button::kBack);
  EXPECT_EQ(fixture.display.shownLevels, book);
  EXPECT_EQ(fixture.viewer->Shown(), 2U);
}

TEST(BookViewer, StopsAtTheNextMarkedFootnoteOrTheEndOfItsContainer) {
  Fixture fixture;
  Open(fixture, "<p>xx<sup><a href='c1.xhtml#a'>1</a><a href='c1.xhtml#b'>2</a></sup></p>",
       "<aside id='a' role='doc-footnote'><p>xx</p><p>xxx</p></aside>"
       "<aside id='b' role='doc-footnote'><p>xxxx</p><p>xxx</p></aside><p>xx</p>");
  ASSERT_TRUE(fixture.Choose({"Footnotes", "Footnote 1"}));
  EXPECT_EQ(fixture.viewer->Glyphs().size(), 5U);
  fixture.Go(Button::kBack);
  ASSERT_TRUE(fixture.Choose({"Footnotes", "Footnote 2"}));
  EXPECT_EQ(fixture.viewer->Glyphs().size(), 7U);
}

TEST(BookViewer, KeepsParagraphIdsInsideANoteAndStopsAtTheNextNoteWithoutAnId) {
  Fixture fixture;
  Open(fixture, "<p>xx<sup><a href='c1.xhtml#outer'>1</a></sup></p>",
       "<aside role='doc-footnote' id='outer'><p>xx</p><p id='paragraph'>xxx</p></aside>"
       "<aside role='doc-footnote'><p>xxxx</p></aside>");
  ASSERT_TRUE(fixture.Choose({"Footnote 1"}));
  EXPECT_EQ(fixture.viewer->Glyphs().size(), 5U);
}

TEST(BookViewer, OffersExplicitLetterReferencesEvenOnTheirOwnLineAndAtTheStartOfANote) {
  Fixture fixture;
  Open(fixture, "<p><a role='doc-noteref' href='c1.xhtml#outer'>a</a></p>",
       "<aside role='doc-footnote' id='outer'><p><a epub:type='noteref' href='#first'>b</a> xx</p>"
       "<p><sup><a role='doc-noteref' href='#second'>c</a></sup> xxx</p></aside>"
       "<aside role='doc-footnote' id='first'>xx</aside><aside role='doc-endnote' id='second'>xxx</aside>");
  ASSERT_TRUE(fixture.Choose({"Footnote a"}));
  ASSERT_TRUE(fixture.Choose({"Footnote b"}));
  EXPECT_EQ(fixture.viewer->Glyphs().size(), 2U);
  fixture.Go(Button::kBack);
  ASSERT_TRUE(fixture.Choose({"Footnote c"}));
  EXPECT_EQ(fixture.viewer->Glyphs().size(), 3U);
}

TEST(BookViewer, OffersAnInferredChildAtTheStartOfALaterParagraph) {
  Fixture fixture;
  Open(fixture, "<p>xx<sup><a href='c1.xhtml#outer'>1</a></sup></p>",
       "<aside role='doc-footnote' id='outer'><p><sup><a href='c0.xhtml'>1</a></sup> xx</p>"
       "<p><sup><a href='#child'>2</a></sup> xxx</p></aside><p id='child'>xx</p>");
  ASSERT_TRUE(fixture.Choose({"Footnote 1"}));
  ASSERT_TRUE(fixture.Choose({"Footnote 2"}));
  EXPECT_EQ(fixture.viewer->Glyphs().size(), 2U);
}

TEST(BookViewer, OmitsARaisedDaggerBacklinkEvenInAnUnmarkedParagraph) {
  Fixture fixture;
  Open(fixture,
       "<p>xx<span id='a355'/><a href='#a406' role='doc-noteref'><sup>†</sup></a></p>"
       "<p id='a406'><sup><a href='#a355' role='doc-backlink'>†</a></sup> xx</p>",
       "");
  ASSERT_TRUE(fixture.Choose({"Footnote †"}));
  fixture.Go(Button::kConfirm);
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
}

TEST(BookViewer, RecognizesTheMatchingReturnMarkerWhenBothDirectionsAreMarkedAsReferences) {
  Fixture fixture;
  Open(fixture, "<p>xx<a epub:type='noteref' href='c1.xhtml#outer' id='source'>1</a></p>",
       "<aside epub:type='footnote' id='outer'><p><a epub:type='noteref' href='c0.xhtml#source'>"
       "&#160;&#160;1</a> xx</p></aside>");
  ASSERT_TRUE(fixture.Choose({"Footnote 1"}));
  fixture.Go(Button::kConfirm);
  EXPECT_FALSE(fixture.viewer->MenuOpen());
}

TEST(BookViewer, ReturnsFromAMissingNestedFootnoteToTheLaterPageThatLinkedIt) {
  Fixture fixture;
  std::string notes = "<aside role='doc-endnote' id='n'>";
  for (int i = 0; i < 7; ++i) {
    notes += "<p>xx</p>";
  }
  notes += "<p>xx<sup><a href='#missing'>a</a></sup></p></aside><p>xxx</p>";
  Open(fixture, "<p>xx<sup><a href='c1.xhtml#n'>1</a></sup></p>", notes);
  ASSERT_TRUE(fixture.Choose({"Footnote 1"}));
  const auto first = fixture.viewer->Lines().front().Place();
  fixture.Go(Button::kDown);
  const auto second = fixture.viewer->Lines().front().Place();
  ASSERT_GT(second, first);
  ASSERT_TRUE(fixture.Choose({"Footnote a"})) << fixture.AllLines();
  EXPECT_TRUE(fixture.Said("book: footnote unavailable"));
  fixture.Go(Button::kBack);
  EXPECT_EQ(fixture.viewer->Lines().front().Place(), second);
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.viewer->Lines().front().Place(), first);
  fixture.Go(Button::kBack);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
}

TEST(BookViewer, LimitsTheDepthOfNestedFootnotesAndReturnsOneLevelAtATime) {
  Fixture fixture;
  std::string notes;
  for (int level = 1; level <= 9; ++level) {
    const auto next = std::to_string(level + 1);
    notes.append("<p id='n").append(std::to_string(level)).append("'>xx<sup><a href='#n");
    notes.append(next).append("'>").append(next).append("</a></sup></p>");
  }
  Open(fixture, "<p>xx<sup><a href='c1.xhtml#n1'>1</a></sup></p>", notes);
  for (unsigned level = 1; level <= 8; ++level) {
    ASSERT_TRUE(fixture.Choose({"Footnote " + std::to_string(level)}));
    ASSERT_EQ(fixture.viewer->Lines().front().block, level - 1);
  }
  // At the limit, Confirm returns, as it does in a note without links.
  fixture.Go(Button::kConfirm);
  ASSERT_FALSE(fixture.viewer->MenuOpen());
  for (unsigned level = 7; level > 0; --level) {
    EXPECT_EQ(fixture.viewer->Lines().front().block, level - 1);
    fixture.Go(Button::kBack);
  }
  EXPECT_EQ(fixture.viewer->Shown(), 2U);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
}

TEST(BookViewer, StopsUnmarkedFootnotesAtTheNextTargetAndKeepsAmbiguousLinksShort) {
  Fixture fixture;
  Open(fixture, "<p>xx<sup><a href='c1.xhtml#endnote_text_1'>1</a><a href='c1.xhtml#other'>2</a></sup></p>",
       "<p id='endnote_text_1'>xx</p><p>xxx</p><p id='endnote_text_2'>xxxx</p>"
       "<p id='other'>xxx</p><p>xxxx</p>");
  ASSERT_TRUE(fixture.Choose({"Footnotes", "Footnote 1"}));
  EXPECT_EQ(fixture.viewer->Glyphs().size(), 5U);
  fixture.Go(Button::kBack);
  ASSERT_TRUE(fixture.Choose({"Footnotes", "Footnote 2"}));
  EXPECT_EQ(fixture.viewer->Glyphs().size(), 3U);
}

TEST(BookViewer, FindsTheSecondFootnoteBeyondAPartialImport) {
  Fixture fixture;
  std::string notes = "<p id='endnote_text_1'>xx</p>";
  for (int i = 0; i < 2400; ++i) {
    notes += "<p>xx xx xx xx</p>";
  }
  notes += "<p id='endnote_text_2'>xxx</p>";
  Open(fixture, "<p>xx<sup><a href='c1.xhtml#endnote_text_1'>1</a></sup></p>", notes);
  ASSERT_TRUE(fixture.Choose({"Footnote 1"}));
  fixture.Go(Button::kDown);
  EXPECT_TRUE(fixture.Said("book: chapter 2: its start imported")) << fixture.AllLines();
  EXPECT_EQ(fixture.StateOf("book", 1), bn::epub::ChapterState::kWhole);
  EXPECT_EQ(fixture.viewer->Shown(), 1U) << fixture.AllLines();
  EXPECT_GT(fixture.viewer->Lines().front().block, 0U);
  fixture.Go(Button::kBack);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
}

TEST(BookViewer, ReadingStatsPauseThroughNestedFootnotesAndResumeTheSameVisit) {
  Fixture fixture;
  Open(fixture, "<p>xx<sup><a href='c1.xhtml#a'>1</a></sup></p>",
       "<p id='a'>xx<sup><a href='#b'>2</a></sup></p><p id='b'>xxx</p>");
  fixture.Wait(5'000'000);
  ASSERT_TRUE(fixture.Choose({"Footnote 1"}));
  const auto paused = fixture.viewer->Statistics().book;
  ASSERT_EQ(paused.pages, 1U);
  fixture.Wait(80'000'000);
  ASSERT_TRUE(fixture.Choose({"Footnote 2"}));
  fixture.Wait(90'000'000);
  fixture.Go(Button::kBack);
  fixture.Wait(60'000'000);
  const auto parent = fixture.viewer->Statistics();
  EXPECT_EQ(parent.book.timeUs, paused.timeUs);
  EXPECT_EQ(parent.session.pages, 1U);
  EXPECT_EQ(parent.lifetime.finished, 0U);
  fixture.Go(Button::kBack);
  ASSERT_EQ(fixture.Where(), "chapter 1 at 0+0");
  fixture.Wait(7'000'000);
  fixture.Go(Button::kDown);
  const auto after = fixture.viewer->Statistics();
  EXPECT_EQ(after.book.pages, 1U);
  EXPECT_EQ(after.book.characters, paused.characters);
  EXPECT_GE(after.book.timeUs, paused.timeUs + 7'000'000);
  EXPECT_LT(after.book.timeUs, paused.timeUs + 7'100'000);
  EXPECT_EQ(after.book.paceTimeUs, after.book.timeUs);
  EXPECT_EQ(after.book.paceCharacters, paused.characters);
  EXPECT_EQ(after.lifetime.timeUs, after.book.timeUs);
}

TEST(BookViewer, SleepingInANestedFootnoteKeepsTheBookPosition) {
  Fixture fixture;
  Open(fixture, "<p>xx<sup><a href='c1.xhtml#a'>1</a></sup></p>",
       "<p id='a'>xx<sup><a href='#b'>2</a></sup></p><p id='b'>xxx</p>");
  fixture.Wait(6'000'000);
  ASSERT_TRUE(fixture.Choose({"Footnote 1"}));
  ASSERT_TRUE(fixture.Choose({"Footnote 2"}));
  const auto paused = fixture.viewer->Statistics().book;
  ASSERT_EQ(paused.pages, 1U);
  fixture.Wait(180'000'000);
  fixture.viewer->Sleep();
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->CurrentState(), BookViewer::State::kAsleep);
  EXPECT_EQ(fixture.LeftAt("book"), "chapter 1 at 0+0");
  fixture.StartAgain();
  const auto restored = fixture.viewer->Statistics();
  EXPECT_EQ(restored.session.pages, 0U);
  EXPECT_EQ(restored.book.pages, 1U);
  EXPECT_EQ(restored.book.timeUs, paused.timeUs);
  EXPECT_EQ(restored.book.paceTimeUs, 0U);
  EXPECT_EQ(restored.lifetime.finished, 0U);
}

TEST(BookViewer, TurnsWithinALongFootnoteAndReturnsToTheSamePage) {
  Fixture fixture;
  std::string note;
  for (int word = 0; word < 200; ++word) {
    note += "xx ";
  }
  Open(fixture, "<p>xx<a role='doc-noteref' href='c1.xhtml#long'>1</a></p>",
       "<p>xx</p><p id='long'>" + note + "</p><p>xxx</p>");
  ASSERT_TRUE(fixture.Choose({"Footnote 1"}));
  const auto first = fixture.viewer->Lines().front().Place();
  EXPECT_EQ(first.block, 1U);
  fixture.Go(Button::kDown);
  ASSERT_GT(fixture.viewer->Lines().front().Place(), first);
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.viewer->Lines().front().Place(), first);
  fixture.Go(Button::kBack);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_EQ(fixture.viewer->Shown(), 2U);
}

TEST(BookViewer, ShowsAFootnotesFirstPageAndThenTheSamePageOfTheBookWhateverComesBeforeEach) {
  Fixture fixture;
  std::string note;
  for (int word = 0; word < 200; ++word) {
    note += "xx ";
  }
  std::string text = "<p>xx<a role='doc-noteref' href='c1.xhtml#long'>1</a></p>";
  for (int i = 0; i < 20; ++i) {
    text += "<p>xx</p>";
  }
  Open(fixture, text, "<p>xx</p><p id='long'>" + note + "</p><p>xxx</p>");
  ASSERT_EQ(fixture.Where(), "chapter 1 at 0+0");
  // Tap, and press buttons that turn a page, before the panel shows the note.
  fixture.SwipeDown();
  fixture.Settle();
  ASSERT_TRUE(fixture.viewer->ShownMenuLabel(0).starts_with("Footnote 1"));
  fixture.TouchItem(0);
  fixture.TouchAt(200, 200);
  fixture.TickUntilRefreshing();
  fixture.TouchAt(200, 200);
  fixture.Press(Button::kDown);
  fixture.Press(Button::kRight);
  fixture.Settle();
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  ASSERT_FALSE(fixture.viewer->Lines().empty());
  const auto first = fixture.viewer->Lines().front().Place();
  EXPECT_EQ(first.block, 1U) << fixture.AllLines();
  EXPECT_EQ(first.into, 0U);
  // A tap counts once the panel shows the note.
  fixture.TouchAt(200, 200);
  fixture.Settle();
  EXPECT_GT(fixture.viewer->Lines().front().Place(), first);
  // Tap before the panel shows the page of the book again.
  fixture.Press(Button::kBack);
  fixture.TouchAt(200, 200);
  fixture.TickUntilRefreshing();
  fixture.TouchAt(200, 200);
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0") << fixture.AllLines();
  fixture.TouchAt(200, 200);
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 5+0") << fixture.AllLines();
}

TEST(BookViewer, ClosesOneFootnoteAndNotTheOneUnderItForTwoTaps) {
  for (const bool refreshing : {false, true}) {
    Fixture fixture;
    Open(fixture, "<p>xx<a role='doc-noteref' href='c1.xhtml#a'>1</a></p>",
         "<p id='a'>xxxx<a role='doc-noteref' href='#b'>2</a></p><p id='b'>xxxxxx</p>");
    const auto book = fixture.display.shownLevels;
    ASSERT_TRUE(fixture.Choose({"Footnote 1"})) << fixture.AllLines();
    const auto under = fixture.display.shownLevels;
    ASSERT_NE(under, book);
    ASSERT_TRUE(fixture.Choose({"Footnote 2"})) << fixture.AllLines();
    ASSERT_NE(fixture.display.shownLevels, under);
    fixture.TouchAt(200, 200);
    if (refreshing) {
      fixture.TickUntilRefreshing();
    }
    fixture.TouchAt(200, 200);
    fixture.Settle();
    EXPECT_EQ(fixture.display.shownLevels, under) << fixture.AllLines();
    fixture.TouchAt(200, 200);
    fixture.Settle();
    EXPECT_EQ(fixture.display.shownLevels, book) << fixture.AllLines();
  }
}

TEST(BookViewer, KeepsAFootnoteOpenAtItsFirstPageIfAButtonIsHeldBeforeItAppears) {
  Fixture fixture;
  std::string note;
  for (int word = 0; word < 200; ++word) {
    note += "xx ";
  }
  Open(fixture, "<p>xx<a role='doc-noteref' href='c1.xhtml#long'>1</a></p>",
       "<p>xx</p><p id='long'>" + note + "</p><p>xxx</p>");
  fixture.Go(Button::kConfirm);
  ASSERT_TRUE(fixture.viewer->ShownMenuLabel(0).starts_with("Footnote 1"));
  // All three wait in the queue: Confirm chooses the footnote, and Right and its
  // hold come too early for it.
  fixture.Press(Button::kConfirm);
  fixture.Hold(Button::kRight);
  fixture.Settle();
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  ASSERT_FALSE(fixture.viewer->Lines().empty());
  EXPECT_EQ(fixture.viewer->Lines().front().Place().block, 1U) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->Lines().front().Place().into, 0U);
}

TEST(BookViewer, TakesAHeldButtonInAFootnoteAsOnePress) {
  using enum bn::core::InputEventKind;
  Fixture fixture;
  std::string note;
  for (int word = 0; word < 400; ++word) {
    note += "xx ";
  }
  Open(fixture, "<p>xx<a role='doc-noteref' href='c1.xhtml#long'>1</a></p>",
       "<p>xx</p><p id='long'>" + note + "</p><p>xxx</p>");
  ASSERT_TRUE(fixture.Choose({"Footnote 1"}));
  const auto first = fixture.viewer->Lines().front().Place();
  // The hold has no effect, whether it arrives after the panel has shown the next
  // page or waits in the queue behind its press.
  fixture.Send(Button::kRight, kPress);
  fixture.Settle();
  const auto second = fixture.viewer->Lines().front().Place();
  ASSERT_GT(second, first);
  fixture.Send(Button::kRight, kHold);
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->Lines().front().Place(), second);
  fixture.Send(Button::kRight, kRelease);
  fixture.Hold(Button::kLeft);
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->Lines().front().Place(), first);
}

TEST(BookViewer, ShowsAnUnavailableFootnoteInsteadOfAnUnrelatedPageForAMissingId) {
  Fixture fixture;
  Open(fixture, "<p>xx<a role='doc-noteref' href='c1.xhtml#missing'>2</a></p>", "<p>xx</p>");
  ASSERT_TRUE(fixture.Choose({"Footnote 2"}));
  EXPECT_TRUE(fixture.Said("book: footnote unavailable")) << fixture.AllLines();
  EXPECT_FALSE(fixture.Said("book: footnote in chapter"));
  fixture.Go(Button::kBack);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
}

TEST(BookViewer, LeavesFootnotesAboveAndBelowThePageOutOfTheMenu) {
  Fixture fixture;
  std::string text = "<p>xx<sup><a href='#n'>1</a></sup> ";
  for (int word = 0; word < 200; ++word) {
    text += "xx ";
  }
  Open(fixture, text + "<a role='doc-noteref' href='#n'>2</a></p><p id='n'>xx</p>", "");
  fixture.Go(Button::kConfirm);
  ASSERT_EQ(fixture.viewer->ShownMenuLabel(0), "Footnote 1");
  fixture.Go(Button::kBack);
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.viewer->First().block, 0U);
  ASSERT_GT(fixture.viewer->First().into, 0U);
  fixture.Go(Button::kConfirm);
  EXPECT_FALSE(fixture.viewer->ShownMenuLabel(0).starts_with("Footnote"));
}

TEST(BookViewer, OmitsChapterTitleLinksAndBacklinksFromTheFootnotes) {
  Fixture fixture;
  Open(fixture,
       "<p><a href='c1.xhtml#toc'>Title</a></p>"
       "<p><a href='c1.xhtml#toc'>Chapter<br/>Title</a></p>"
       "<p role='doc-footnote'><sup><a href='#ref'>1</a></sup> xx</p>"
       "<p><a href='#n-backlink'><sup>*</sup></a> xx</p>"
       "<p><a href='#ref'>xx</a></p>",
       "<p id='toc'>xx</p>", false);
  fixture.Go(Button::kConfirm);
  EXPECT_FALSE(fixture.viewer->ShownMenuLabel(0).starts_with("Footnote"));
}

TEST(BookViewer, SleepingWithAFootnoteOpenKeepsThePageUnderneathIt) {
  Fixture fixture;
  Open(fixture, "<p>xx<a role='doc-noteref' href='c1.xhtml#n'>3</a></p>", "<p id='n'>xxx</p>");
  ASSERT_TRUE(fixture.Choose({"Footnote 3"}));
  fixture.viewer->Sleep();
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->CurrentState(), BookViewer::State::kAsleep);
  EXPECT_EQ(fixture.LeftAt("book"), "chapter 1 at 0+0");
}

}  // namespace
