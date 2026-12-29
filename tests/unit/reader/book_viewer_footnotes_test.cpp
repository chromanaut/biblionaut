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

TEST(BookViewer, OffersTheReferencesOnTheDisplayedPageEvenAfterDrawingAhead) {
  Fixture fixture;
  fixture.drawAhead = true;
  fixture.pageLines = true;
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
