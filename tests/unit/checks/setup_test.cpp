#include "checks/setup.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "app_fixture.h"
#include "checks/book_check.h"
#include "checks/import_check.h"
#include "checks/layout_check.h"
#include "checks/pages_check.h"
#include "checks/power_check.h"
#include "checks/storage_check.h"
#include "core/frame.h"
#include "core/input.h"
#include "core/power.h"
#include "core/storage.h"
#include "reader/card_paths.h"
#include "stream_fakes.h"
#include "test_books.h"
#include "test_bundles.h"
#include "zip_builder.h"

// The application running each check that a setup function gives it: once
// at start, and again whenever the Power button is pressed.

namespace {

using bn::core::FrameType;
using bn::test::AppFixture;
using bn::test::StreamItem;

TEST(AppWithChecks, CanCheckStorageAtStartAndAtEachPressOfPower) {
  AppFixture fixture;
  const bn::checks::StorageCheck* const storageCheck = bn::checks::CheckStorage(fixture.app);
  fixture.app.Start();
  ASSERT_NE(storageCheck, nullptr);
  EXPECT_EQ(storageCheck->CurrentState(), bn::checks::StorageCheck::State::kRunning);
  fixture.RunFor(15'000'000);
  EXPECT_EQ(storageCheck->CurrentState(), bn::checks::StorageCheck::State::kPassed);
  EXPECT_NE(fixture.Metrics().find("storage_check=1["), std::string::npos) << fixture.Metrics();
  const int changesInOneRun = fixture.storage.changes;
  EXPECT_GT(changesInOneRun, 64);
  EXPECT_FALSE(fixture.storage.Has("/biblionaut-check")) << "the check removes what it wrote";

  // Power runs it again.
  fixture.input.Press(bn::core::Button::kPower, fixture.clock.now);
  fixture.RunFor(100'000);
  EXPECT_EQ(storageCheck->CurrentState(), bn::checks::StorageCheck::State::kRunning);
  fixture.RunFor(15'000'000);
  EXPECT_EQ(storageCheck->CurrentState(), bn::checks::StorageCheck::State::kPassed);
  EXPECT_EQ(fixture.storage.changes, 2 * changesInOneRun);
}

TEST(AppWithChecks, LooksForACardAgainWhenPowerIsPressed) {
  AppFixture fixture;
  fixture.storage.present = false;
  const bn::checks::StorageCheck* const storageCheck = bn::checks::CheckStorage(fixture.app);
  fixture.app.Start();
  fixture.RunFor(200'000);
  EXPECT_EQ(storageCheck->CurrentState(), bn::checks::StorageCheck::State::kIdle) << "no card to check";

  // Still no card: the check reports that.
  fixture.input.Press(bn::core::Button::kPower, fixture.clock.now);
  fixture.RunFor(200'000);
  EXPECT_EQ(storageCheck->CurrentState(), bn::checks::StorageCheck::State::kFailed);
  EXPECT_EQ(storageCheck->FailedStatus(), bn::core::StorageStatus::kAbsent);

  // A card goes in.
  fixture.storage.present = true;
  fixture.input.Press(bn::core::Button::kPower, fixture.clock.now);
  fixture.RunFor(15'000'000);
  EXPECT_EQ(storageCheck->CurrentState(), bn::checks::StorageCheck::State::kPassed);
  EXPECT_NE(fixture.Metrics().find("storage_ok=1["), std::string::npos) << fixture.Metrics();
}

TEST(AppWithChecks, FindsACardAgainThatWasTakenOutAndPutBack) {
  AppFixture fixture;
  const bn::checks::StorageCheck* const storageCheck = bn::checks::CheckStorage(fixture.app);
  fixture.app.Start();
  fixture.RunFor(15'000'000);
  ASSERT_EQ(storageCheck->CurrentState(), bn::checks::StorageCheck::State::kPassed);

  // The card comes out: the check reports that there is none.
  fixture.storage.TakeOut();
  fixture.input.Press(bn::core::Button::kPower, fixture.clock.now);
  fixture.RunFor(200'000);
  EXPECT_EQ(storageCheck->CurrentState(), bn::checks::StorageCheck::State::kFailed);
  EXPECT_EQ(storageCheck->FailedStatus(), bn::core::StorageStatus::kAbsent);
  fixture.RunFor(5'100'000);
  EXPECT_NE(fixture.Metrics().find("storage_ok=0["), std::string::npos) << fixture.Metrics();

  // It goes back in.
  fixture.storage.PutBack();
  fixture.input.Press(bn::core::Button::kPower, fixture.clock.now);
  fixture.RunFor(15'000'000);
  EXPECT_EQ(storageCheck->CurrentState(), bn::checks::StorageCheck::State::kPassed);
  EXPECT_NE(fixture.Metrics().find("storage_ok=1["), std::string::npos) << fixture.Metrics();
}

TEST(AppWithChecks, CanReadTheBooksOnTheCardAtStartAndAtEachPressOfPower) {
  using BookState = bn::checks::BookCheck::State;
  AppFixture fixture;
  bn::test::ZipBuilder builder;
  builder.Add("mimetype", {'a', 'b', 'c'});
  builder.Add("OEBPS/chapter.xhtml", std::vector<std::uint8_t>(20'000, 'x'), {.deflate = true});
  fixture.storage.Put("/books/a.epub", builder.Finish());
  const bn::checks::BookCheck* const bookCheck = bn::checks::CheckBooks(fixture.app);
  fixture.app.Start();
  ASSERT_NE(bookCheck, nullptr);
  EXPECT_EQ(bookCheck->CurrentState(), BookState::kRunning);
  fixture.RunFor(5'100'000);
  EXPECT_EQ(bookCheck->CurrentState(), BookState::kPassed);
  EXPECT_EQ(bookCheck->Totals().bytesOut, 20'003u);
  EXPECT_NE(fixture.Metrics().find("book_check=1["), std::string::npos) << fixture.Metrics();
  EXPECT_EQ(fixture.storage.changes, 0) << "the check writes nothing";

  // The check sends what it found as text.
  const auto passedLines = [&fixture, bookCheck] {
    int count = 0;
    for (const StreamItem& item : fixture.ItemsOfType(FrameType::kText)) {
      count += item.Text() == "book check: passed. 1 book, 2 entries, 20003 bytes read from " +
                                  std::to_string(bookCheck->Totals().bytesIn) + " in the files."
                   ? 1
                   : 0;
    }
    return count;
  };
  EXPECT_EQ(passedLines(), 1);

  // Power runs it again.
  const int opensInOneRun = fixture.storage.opens;
  EXPECT_EQ(opensInOneRun, 4) << "the check opens the book twice, for its directory and for its entries, to find its "
                                 "package, and twice again to read it";
  fixture.input.Press(bn::core::Button::kPower, fixture.clock.now);
  fixture.RunFor(200'000);
  EXPECT_EQ(bookCheck->CurrentState(), BookState::kPassed);
  EXPECT_EQ(fixture.storage.opens, 2 * opensInOneRun);
  EXPECT_EQ(passedLines(), 2);
}

TEST(AppWithChecks, LooksForACardAgainBeforeReadingTheBooksWhenPowerIsPressed) {
  using BookState = bn::checks::BookCheck::State;
  AppFixture fixture;
  bn::test::ZipBuilder builder;
  builder.Add("mimetype", {'a', 'b', 'c'});
  fixture.storage.Put("/books/a.epub", builder.Finish());
  fixture.storage.present = false;
  const bn::checks::BookCheck* const bookCheck = bn::checks::CheckBooks(fixture.app);
  fixture.app.Start();
  fixture.RunFor(200'000);
  EXPECT_EQ(bookCheck->CurrentState(), BookState::kIdle) << "no card to read from";

  // Still no card: the check reports that.
  fixture.input.Press(bn::core::Button::kPower, fixture.clock.now);
  fixture.RunFor(200'000);
  EXPECT_EQ(bookCheck->CurrentState(), BookState::kFailed);

  // A card goes in.
  fixture.storage.present = true;
  fixture.input.Press(bn::core::Button::kPower, fixture.clock.now);
  fixture.RunFor(200'000);
  EXPECT_EQ(bookCheck->CurrentState(), BookState::kPassed);
  EXPECT_EQ(bookCheck->Books(), 1u);
}

TEST(AppWithChecks, CanTimeTheLayoutCodeAtStartAndAtEachPressOfPower) {
  using LayoutState = bn::checks::LayoutCheck::State;
  AppFixture fixture;
  const std::string text = "The lamp was lit before anyone had asked for it.\n\nAnd the harbour went on.\n";
  fixture.storage.Put(std::string(bn::checks::LayoutCheck::kTextPath), {text.begin(), text.end()});
  const bn::checks::LayoutCheck* const layoutCheck = bn::checks::CheckLayout(fixture.app);
  fixture.app.Start();
  ASSERT_NE(layoutCheck, nullptr);
  EXPECT_EQ(layoutCheck->CurrentState(), LayoutState::kRunning);
  EXPECT_FALSE(fixture.app.Idle()) << "the check is running";
  fixture.RunFor(5'100'000);
  EXPECT_EQ(layoutCheck->CurrentState(), LayoutState::kPassed);
  EXPECT_TRUE(fixture.app.Idle());
  EXPECT_EQ(layoutCheck->PassFigures(0).paragraphs, 2U);
  // With no table on the card, the application passes the check American
  // English's table.
  EXPECT_TRUE(layoutCheck->HyphenatingBuiltIn());
  EXPECT_EQ(layoutCheck->Passes(), 3U);
  EXPECT_NE(fixture.Metrics().find("layout_check=1["), std::string::npos) << fixture.Metrics();
  EXPECT_EQ(fixture.storage.changes, 0) << "the check writes nothing";

  const auto passedLines = [&fixture] {
    int count = 0;
    for (const StreamItem& item : fixture.ItemsOfType(FrameType::kText)) {
      count += item.Text() == "layout check: passed." ? 1 : 0;
    }
    return count;
  };
  EXPECT_EQ(passedLines(), 1);

  // Power runs it again.
  fixture.input.Press(bn::core::Button::kPower, fixture.clock.now);
  fixture.RunFor(200'000);
  EXPECT_EQ(layoutCheck->CurrentState(), LayoutState::kPassed);
  EXPECT_EQ(passedLines(), 2);
}

TEST(AppWithChecks, CanLayOutTheBundlesOnTheCardInPagesAtStartAndAtEachPressOfPower) {
  using PagesState = bn::checks::PagesCheck::State;
  AppFixture fixture;
  // The test writes the card before the application looks for it.
  ASSERT_EQ(fixture.storage.Start(), bn::core::StorageStatus::kOk);
  bn::test::PutBundle(fixture.storage, std::string(bn::checks::PagesCheck::kFolder) + "/a.bundle",
                      {bn::test::MadeUpChapter(1, 12)});
  const int changesBefore = fixture.storage.changes;
  const bn::checks::PagesCheck* const pagesCheck = bn::checks::CheckPages(fixture.app);
  fixture.app.Start();
  ASSERT_NE(pagesCheck, nullptr);
  EXPECT_EQ(pagesCheck->CurrentState(), PagesState::kRunning);
  EXPECT_FALSE(fixture.app.Idle()) << "the check is running";
  fixture.RunFor(5'100'000);
  EXPECT_EQ(pagesCheck->CurrentState(), PagesState::kPassed);
  EXPECT_TRUE(fixture.app.Idle());
  EXPECT_EQ(pagesCheck->Bundles(), 1U);
  EXPECT_EQ(pagesCheck->Totals().blocks, 12U);
  // The application passes the check American English's table.
  EXPECT_TRUE(pagesCheck->Hyphenating());
  EXPECT_NE(fixture.Metrics().find("pages_check=1["), std::string::npos) << fixture.Metrics();
  EXPECT_EQ(fixture.storage.changes, changesBefore) << "the check writes nothing";

  const auto passedLines = [&fixture] {
    int count = 0;
    for (const StreamItem& item : fixture.ItemsOfType(FrameType::kText)) {
      count += item.Text() == "pages check: passed." ? 1 : 0;
    }
    return count;
  };
  EXPECT_EQ(passedLines(), 1);

  // Power runs it again.
  fixture.input.Press(bn::core::Button::kPower, fixture.clock.now);
  fixture.RunFor(5'100'000);
  EXPECT_EQ(pagesCheck->CurrentState(), PagesState::kPassed);
  EXPECT_EQ(passedLines(), 2);
}

TEST(AppWithChecks, CanImportTheBooksOnTheCardAtStartAndAtEachPressOfPower) {
  using ImportState = bn::checks::ImportCheck::State;
  AppFixture fixture;
  fixture.storage.Put("/books/a.epub", bn::test::Epub(bn::test::BookOfEveryKind()));
  const bn::checks::ImportCheck* const importCheck = bn::checks::CheckImport(fixture.app);
  fixture.app.Start();
  ASSERT_NE(importCheck, nullptr);
  EXPECT_EQ(importCheck->CurrentState(), ImportState::kRunning);
  EXPECT_EQ(importCheck->Folder(), bn::checks::ImportCheck::kFolder);
  fixture.RunFor(5'100'000);
  EXPECT_EQ(importCheck->CurrentState(), ImportState::kPassed);
  EXPECT_EQ(importCheck->Books(), 1U);
  EXPECT_EQ(importCheck->Totals().documents, 5U);
  EXPECT_NE(fixture.Metrics().find("import_check=1["), std::string::npos) << fixture.Metrics();
  // It writes the book's bundle to the card.
  ASSERT_TRUE(fixture.storage.Has(std::string(bn::checks::ImportCheck::kFolder) + "/" +
                                  bn::reader::BundleName("/books/a.epub")));
  const std::vector<std::uint8_t> first = fixture.storage.Contents(std::string(bn::checks::ImportCheck::kFolder) + "/" +
                                                                   bn::reader::BundleName("/books/a.epub"));

  const auto passedLines = [&fixture] {
    int count = 0;
    for (const StreamItem& item : fixture.ItemsOfType(FrameType::kText)) {
      count += item.Text() == "import check: passed." ? 1 : 0;
    }
    return count;
  };
  EXPECT_EQ(passedLines(), 1);

  // Power runs it again, and the check makes the same bundle.
  fixture.input.Press(bn::core::Button::kPower, fixture.clock.now);
  fixture.RunFor(5'100'000);
  EXPECT_EQ(importCheck->CurrentState(), ImportState::kPassed);
  EXPECT_EQ(passedLines(), 2);
  EXPECT_EQ(fixture.storage.Contents(std::string(bn::checks::ImportCheck::kFolder) + "/" +
                                     bn::reader::BundleName("/books/a.epub")),
            first);
}

TEST(AppWithChecks, SetsTheImportChecksBudgetFromTheMemoryTheDeviceHas) {
  const auto firstLine = [](std::size_t psram) {
    AppFixture fixture{psram};
    fixture.storage.Put("/books/a.epub", bn::test::Epub(bn::test::BookOfEveryKind()));
    bn::checks::CheckImport(fixture.app);
    fixture.app.Start();
    fixture.RunFor(5'100'000);
    for (const StreamItem& item : fixture.ItemsOfType(FrameType::kText)) {
      if (item.Text().starts_with("import check: builds a bundle in ")) {
        return item.Text();
      }
    }
    return std::string();
  };
  const std::string without = firstLine(0);
  EXPECT_TRUE(without.ends_with("the parser has 24576 bytes, the table of rules 24576, the package reader 24576."))
      << without;
  const std::string with = firstLine(8388608);
  EXPECT_TRUE(with.ends_with("the parser has 65536 bytes, the table of rules 65536, the package reader 131072."))
      << with;
}

TEST(AppWithChecks, MakesTheBundlesOfImportedBooksInTheGivenFolder) {
  AppFixture fixture;
  fixture.storage.Put("/books/a.epub", bn::test::Epub(bn::test::BookOfEveryKind()));
  const bn::checks::ImportCheck* const importCheck = bn::checks::CheckImport(fixture.app, bn::reader::kBundleFolder);
  fixture.app.Start();
  ASSERT_NE(importCheck, nullptr);
  EXPECT_EQ(importCheck->Folder(), bn::reader::kBundleFolder);
  fixture.RunFor(5'100'000);
  EXPECT_EQ(importCheck->CurrentState(), bn::checks::ImportCheck::State::kPassed);
  EXPECT_TRUE(
      fixture.storage.Has(std::string(bn::reader::kBundleFolder) + "/" + bn::reader::BundleName("/books/a.epub")));
  EXPECT_FALSE(fixture.storage.Has("/imported"));
}

TEST(AppWithChecks, CanRecordTheBatteryAndPassesEveryButtonEventToThePowerCheck) {
  AppFixture fixture;
  fixture.power.external = false;
  fixture.power.canSleep = true;
  const bn::checks::PowerCheck* const powerCheck =
      bn::checks::CheckPower(fixture.app, {.mode = bn::core::PowerMode::kLightSleep, .awakeAtStartUs = 1'000'000});
  ASSERT_NE(powerCheck, nullptr);
  fixture.app.Start();
  EXPECT_EQ(fixture.power.modesAsked, std::vector<bn::core::PowerMode>{bn::core::PowerMode::kLightSleep});
  EXPECT_EQ(powerCheck->FileNumber(), 1U);
  // The check keeps the device awake at first, and then releases it.
  EXPECT_FALSE(fixture.app.Idle());
  fixture.RunFor(1'100'000);
  EXPECT_TRUE(fixture.app.Idle());

  fixture.input.Press(bn::core::Button::kLeft, fixture.clock.now);
  fixture.app.Tick();
  const bn::test::FakeStorage::Bytes& file = fixture.storage.Contents("/biblionaut-power/0001.log");
  const std::string text(file.begin(), file.end());
  EXPECT_NE(text.find(" press left, received by the loop "), std::string::npos) << text;

  // A press of Power does not start the record again, and does not put the
  // device to sleep even though it could sleep: the button belongs to the
  // checks.
  fixture.input.Press(bn::core::Button::kPower, fixture.clock.now);
  fixture.app.Tick();
  EXPECT_EQ(powerCheck->FileNumber(), 1U);
  EXPECT_EQ(fixture.power.starts, 1);
  fixture.RunFor(200'000);
  EXPECT_EQ(fixture.power.sleeps, 0);
  EXPECT_FALSE(fixture.app.Asleep());

  // With no card the check still runs, and reports what it finds on the stream.
  AppFixture noCard;
  noCard.storage.present = false;
  const bn::checks::PowerCheck* const noCardPowerCheck = bn::checks::CheckPower(noCard.app, {});
  noCard.app.Start();
  ASSERT_NE(noCardPowerCheck, nullptr);
  EXPECT_EQ(noCardPowerCheck->CurrentState(), bn::checks::PowerCheck::State::kRunning);
  EXPECT_EQ(noCardPowerCheck->FileNumber(), 0U);
  EXPECT_EQ(noCard.power.starts, 1);

  // Unless asked to, the application keeps no record.
  AppFixture plain;
  plain.app.Start();
  plain.RunFor(1'000'000);
  EXPECT_EQ(plain.power.starts, 0);
  EXPECT_EQ(plain.storage.entries.count("/biblionaut-power"), 0U);
}

TEST(AppWithChecks, BeginsEveryCheckItIsGiven) {
  // With five of them requested at once, which no build does, the application
  // begins each one: none has taken the place of another among its checks.
  AppFixture fixture;
  const bn::checks::StorageCheck* const storageCheck = bn::checks::CheckStorage(fixture.app);
  const bn::checks::BookCheck* const bookCheck = bn::checks::CheckBooks(fixture.app);
  const bn::checks::LayoutCheck* const layoutCheck = bn::checks::CheckLayout(fixture.app);
  const bn::checks::PagesCheck* const pagesCheck = bn::checks::CheckPages(fixture.app);
  const bn::checks::PowerCheck* const powerCheck = bn::checks::CheckPower(fixture.app, {});
  fixture.app.Start();
  fixture.RunFor(100'000, 10'000);
  ASSERT_NE(storageCheck, nullptr);
  ASSERT_NE(bookCheck, nullptr);
  ASSERT_NE(layoutCheck, nullptr);
  ASSERT_NE(pagesCheck, nullptr);
  ASSERT_NE(powerCheck, nullptr);
  EXPECT_NE(storageCheck->CurrentState(), bn::checks::StorageCheck::State::kIdle);
  EXPECT_NE(bookCheck->CurrentState(), bn::checks::BookCheck::State::kIdle);
  EXPECT_NE(layoutCheck->CurrentState(), bn::checks::LayoutCheck::State::kIdle);
  EXPECT_NE(pagesCheck->CurrentState(), bn::checks::PagesCheck::State::kIdle);
  EXPECT_EQ(powerCheck->CurrentState(), bn::checks::PowerCheck::State::kRunning);
}

}  // namespace
