#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "books/card_paths.h"
#include "books/reading_stats.h"
#include "core/light.h"
#include "core/slot_file.h"
#include "desk_fixture.h"
#include "draw/font.h"
#include "font_image.h"
#include "haptics_fakes.h"
#include "layout/face_setting.h"
#include "layout/reading_choices.h"
#include "light_fakes.h"
#include "reader/book_viewer.h"
#include "settings/reader_settings.h"
#include "settings/settings_file.h"
#include "storage_fakes.h"
#include "stream_fakes.h"
#include "viewer_fixture.h"

// The settings that the viewer keeps, and the light, its warmth, and the
// vibration.

namespace {

using bn::core::Button;
using bn::core::InputEventKind;
using bn::reader::BookViewer;
using bn::reader::SleepScreen;
using bn::test::viewer::Fixture;
using bn::test::viewer::Short;

TEST(BookViewer, StartsInTheBookSizeTypefaceAndAlignmentThatItKeptInItsSettings) {
  Fixture fixture;
  fixture.Book("a", {Short(12)});
  fixture.Book("b", {Short(12)});
  fixture.Start();
  fixture.Settle();
  ASSERT_TRUE(fixture.Choose({"Library", "b"}));
  ASSERT_TRUE(fixture.ChooseText("Size", "Small"));
  ASSERT_TRUE(fixture.ChooseText("Typeface", "Sans"));
  ASSERT_TRUE(fixture.ChooseText("Alignment", "Justified"));
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  EXPECT_TRUE(fixture.Said("book: its settings are saved")) << fixture.AllLines();
  ASSERT_TRUE(fixture.storage.Has(std::string(bn::reader::kSettingsPath)));

  // Put files on the card that a listing of the folder returns before the saved
  // book. The viewer must still open that book.
  for (int i = 0; i < 20; ++i) {
    fixture.storage.Put("/books/extra" + std::to_string(i) + ".txt", {1});
  }
  fixture.storage.listBackwards = true;
  fixture.StartAgain();
  EXPECT_TRUE(fixture.Said("book: its settings are read: 20 px at 217 ppi, the sans, justified")) << fixture.AllLines();
  EXPECT_EQ(fixture.BookPlace(), 1U);
  EXPECT_EQ(fixture.viewer->Size(), 20);
  EXPECT_EQ(fixture.viewer->Role(), bn::draw::FaceRole::kSans);
  EXPECT_EQ(fixture.viewer->Justification(), bn::layout::Justification::kJustified);
  // Nothing changed, so the viewer does not save the settings again.
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  EXPECT_FALSE(fixture.Said("book: its settings are saved")) << fixture.AllLines();
}

TEST(BookViewer, UsesANewImagesFirstFamilyUntilTheReaderChoosesATypeface) {
  Fixture fixture;
  fixture.Book("a", {Short(30)});
  // Installs an image with a serif family for each letter in `names`. Each
  // family has one size, which identifies the face in use.
  std::uint32_t checksum = 0;
  const auto install = [&](std::string_view names) {
    fixture.Stop();
    std::vector<bn::test::ImageFace> faces;
    std::vector<std::uint8_t> table;
    for (std::size_t i = 0; i < names.size(); ++i) {
      faces.push_back(bn::test::viewer::TestFace(0, 0, names[i] == 'A' ? 20 : 30));
      table.push_back(static_cast<std::uint8_t>(i));
    }
    for (const char name : names) {
      const std::size_t record = table.size();
      table.resize(record + 48);
      table[record + 1] = 1;
      table[record + 2] = static_cast<std::uint8_t>(name);
    }
    fixture.image = bn::test::WithLines(bn::test::FontImageBytes(faces), {}, ++checksum, table);
    fixture.StartAgain();
  };
  install("A");
  fixture.Go(Button::kDown);
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  ASSERT_TRUE(fixture.Said("book: its settings are saved")) << fixture.AllLines();
  install("BA");
  EXPECT_EQ(fixture.viewer->Size(), 30);

  ASSERT_TRUE(fixture.ChooseText("Typeface", "A"));
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  install("BA");
  EXPECT_EQ(fixture.viewer->Size(), 20);
}

TEST(BookViewer, RemembersANamedFamilyAcrossReorderedAndMissingFaces) {
  Fixture fixture;
  fixture.Book("a", {Short(30)});
  const auto install = [&](bool reversed) {
    fixture.Stop();
    using bn::test::viewer::TestFace;
    // Each of the two serif families has its own size, which identifies the
    // face in use.
    std::array<std::uint8_t, 98> table{};
    table[1] = 1;
    table[3] = table[51] = 1;
    table[4] = reversed ? 'B' : 'A';
    table[52] = reversed ? 'A' : 'B';
    fixture.image = bn::test::WithLines(
        bn::test::FontImageBytes({TestFace(0, 0, reversed ? 30 : 20), TestFace(0, 0, reversed ? 20 : 30)}), {},
        reversed ? 2 : 1, table);
    fixture.StartAgain();
  };
  install(false);
  ASSERT_EQ(fixture.viewer->Size(), 20);
  fixture.Go(Button::kDown);
  const auto place = fixture.Where();
  ASSERT_TRUE(fixture.ChooseText("Typeface", "B"));
  EXPECT_EQ(fixture.Where(), place);
  EXPECT_EQ(fixture.viewer->Size(), 30);
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  fixture.StartAgain();
  EXPECT_EQ(fixture.viewer->Size(), 30);
  install(true);
  EXPECT_EQ(fixture.viewer->Size(), 30);
  fixture.Stop();
  fixture.image = bn::test::FontImageBytes({bn::test::viewer::TestFace(1, 0, 24)});
  fixture.StartAgain();
  ASSERT_EQ(fixture.viewer->Size(), 24);
  ASSERT_TRUE(fixture.ChooseText("Margins", "32 px"));
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  install(false);
  EXPECT_EQ(fixture.viewer->Margin(), 32);
  EXPECT_EQ(fixture.Where(), place);
  EXPECT_EQ(fixture.viewer->Size(), 30);
  ASSERT_TRUE(fixture.ChooseText("Typeface", "A"));
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  install(true);
  EXPECT_EQ(fixture.viewer->Size(), 20);
}

TEST(BookViewer, ChangingMarginsReflowsTheCurrentPageAndPersistsAcrossBooksAndRestarts) {
  Fixture fixture;
  fixture.margin = 32;
  fixture.Book("a", {Short(60)});
  fixture.Book("b", {Short(30)});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  const auto place = fixture.Where();
  ASSERT_EQ(fixture.viewer->Margin(), 32);
  ASSERT_EQ(fixture.viewer->Lines().size(), 9U);
  ASSERT_TRUE(fixture.ChooseText("Margins", "40 px"));
  EXPECT_EQ(fixture.Where(), place);
  EXPECT_EQ(fixture.viewer->Margin(), 40);
  EXPECT_EQ(fixture.viewer->Lines().size(), 8U);
  const auto lefts = fixture.LeftsAt(bn::test::viewer::TopOfLine(0, 40));
  ASSERT_FALSE(lefts.empty());
  EXPECT_EQ(lefts.front(), 40);
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  fixture.StartAgain();
  EXPECT_EQ(fixture.viewer->Margin(), 40);
  EXPECT_EQ(fixture.Where(), place);
  ASSERT_TRUE(fixture.Choose({"Library", "b"}));
  EXPECT_EQ(fixture.viewer->Margin(), 40);
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 8+0");
}

// The image has the sizes 20 and 30. This class adds a larger face for
// paragraphs, so that a change of size also changes the lines.
class ResizableText final : public bn::layout::ParagraphFace {
 public:
  bn::layout::BodyRange BodySizes(bn::draw::FamilyId) const noexcept override { return {30, 38}; }
  bn::draw::Face For(std::string_view, std::uint16_t pixels) const noexcept override {
    return pixels == 38 ? image.FaceAt(0) : bn::draw::Face{};
  }

  const std::vector<std::uint8_t> bytes =
      bn::test::FontImageBytes({bn::test::TestFace(bn::test::kSerif, bn::test::kRegular, 38)});
  bn::draw::FontImage image;
};

TEST(BookViewer, ReadingStatsKeepOnePageLimitWhenRuntimeResizingPreservesTheText) {
  ResizableText text;
  ASSERT_EQ(text.image.Open(text.bytes), bn::draw::FontStatus::kOk);
  Fixture fixture;
  fixture.paragraphFace = &text;
  fixture.Book("book", {Short(3), Short(30)});
  fixture.StartAgain();
  ASSERT_EQ(fixture.viewer->Size(), 30);
  fixture.Wait(70'000'000);
  ASSERT_TRUE(fixture.ChooseText("Size", "38 px"));
  ASSERT_EQ(fixture.viewer->Size(), 38);
  ASSERT_EQ(fixture.viewer->Lines().size(), 3U);
  fixture.Wait(60'000'000);
  fixture.Go(Button::kDown);
  const auto totals = fixture.viewer->Statistics();
  EXPECT_EQ(totals.book.pages, 1U);
  EXPECT_EQ(totals.book.characters, 6U);
  EXPECT_EQ(totals.book.timeUs, bn::reader::ReadingStats::kMaximumUs);
  EXPECT_EQ(totals.session.timeUs, totals.book.timeUs);
  EXPECT_EQ(totals.book.paceTimeUs, 0U);
}

TEST(BookViewer, ReadingStatsDoNotTreatRuntimeReflowAsAForwardTurn) {
  ResizableText text;
  ASSERT_EQ(text.image.Open(text.bytes), bn::draw::FontStatus::kOk);
  Fixture fixture;
  fixture.paragraphFace = &text;
  fixture.Book("book", {Short(60)});
  fixture.StartAgain();
  const auto original = fixture.viewer->Lines().size();
  fixture.Wait(5'000'000);
  ASSERT_TRUE(fixture.ChooseText("Size", "38 px", true));
  const auto paused = fixture.viewer->Statistics().book;
  ASSERT_EQ(paused.pages, 1U);
  fixture.Wait(90'000'000);
  fixture.Go(Button::kBack);
  fixture.Go(Button::kBack);
  ASSERT_EQ(fixture.viewer->Size(), 38);
  ASSERT_EQ(fixture.Where(), "chapter 1 at 0+0");
  const auto resized = fixture.viewer->Lines().size();
  ASSERT_LT(resized, original);
  fixture.Wait(7'000'000);
  fixture.Go(Button::kDown);
  const auto totals = fixture.viewer->Statistics().book;
  EXPECT_EQ(totals.pages, 2U);
  EXPECT_EQ(totals.characters, 2 * (original + resized));
  EXPECT_EQ(totals.paceCharacters, 2 * resized);
  EXPECT_GE(totals.paceTimeUs, 7'000'000U);
  EXPECT_LT(totals.paceTimeUs, 7'100'000U);
  EXPECT_EQ(totals.timeUs, paused.timeUs + totals.paceTimeUs);
}

TEST(BookViewer, PreservesAnExactSizeAcrossDenserAndRasterOnlyReadersUntilAnExplicitChoice) {
  Fixture fixture;
  fixture.Book("book", {Short(20)});
  bn::reader::SettingsFile file(fixture.storage);
  bn::reader::ReaderSettings saved;
  ASSERT_TRUE(saved.SetBook(Fixture::EpubOf("book")));
  saved.bodySize = {31, 235};
  ASSERT_EQ(file.Write(bn::reader::kSettingsPath, saved), bn::core::SlotStatus::kOk);
  struct Scalable final : bn::layout::ParagraphFace {
    bn::layout::BodyRange BodySizes(bn::draw::FamilyId) const noexcept override { return {22, 38}; }
    bn::draw::Face For(std::string_view, std::uint16_t) const noexcept override { return {}; }
  } scalable;
  const auto restart = [&](std::uint16_t density, bool runtime, std::uint16_t expected) {
    fixture.pixelsPerInch = density;
    fixture.paragraphFace = runtime ? &scalable : nullptr;
    fixture.Start();
    fixture.Settle();
    ASSERT_TRUE(fixture.viewer->HasPage()) << fixture.AllLines();
    EXPECT_EQ(fixture.viewer->Size(), expected);
  };
  ASSERT_NO_FATAL_FAILURE(restart(217, true, 29));  // 31 pixels at 235 ppi, converted to this panel and rounded.
  ASSERT_NO_FATAL_FAILURE(restart(300, true, 38));  // 40 pixels, limited to 38.
  ASSERT_TRUE(fixture.ChooseText("Alignment", "Justified"));
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  saved.justification = bn::layout::Justification::kJustified;
  EXPECT_EQ(file.Read(bn::reader::kSettingsPath), saved);
  ASSERT_NO_FATAL_FAILURE(restart(217, false, 30));
  ASSERT_TRUE(fixture.ChooseText("Alignment", "Left"));
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  saved.justification = bn::layout::Justification::kRagged;
  EXPECT_EQ(file.Read(bn::reader::kSettingsPath), saved);
  ASSERT_NO_FATAL_FAILURE(restart(235, true, 31));
  ASSERT_NO_FATAL_FAILURE(restart(217, false, 30));
  ASSERT_TRUE(fixture.ChooseText("Size", "Small"));
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  saved.bodySize = {20, 217};
  EXPECT_EQ(file.Read(bn::reader::kSettingsPath), saved);
}

TEST(BookViewer, KeepsASizeAboveTheInstalledRangeUntilTheReaderChoosesAnotherSize) {
  Fixture fixture;
  fixture.Book("book", {Short(20)});
  bn::reader::SettingsFile file(fixture.storage);
  bn::reader::ReaderSettings settings;
  ASSERT_TRUE(settings.SetBook(Fixture::EpubOf("book")));
  settings.bodySize = {40, 217};
  ASSERT_EQ(file.Write(bn::reader::kSettingsPath, settings), bn::core::SlotStatus::kOk);
  fixture.Start();
  fixture.Settle();
  // This image has only 20 and 30. When the viewer saves another setting, it
  // keeps 40 pixels.
  EXPECT_EQ(fixture.viewer->Size(), 30);
  ASSERT_TRUE(fixture.ChooseText("Alignment", "Justified"));
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  settings.justification = bn::layout::Justification::kJustified;
  EXPECT_EQ(file.Read(bn::reader::kSettingsPath), settings);

  ASSERT_TRUE(fixture.ChooseText("Size", "Small"));
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  settings.bodySize = {20, 217};
  EXPECT_EQ(file.Read(bn::reader::kSettingsPath), settings);
}

TEST(BookViewer, LimitsTheSavedMarginWithoutReplacingItOnASmallerPanel) {
  Fixture fixture;
  fixture.Book("a", {Short(20)});
  fixture.Start();
  fixture.Settle();
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  bn::reader::SettingsFile file(fixture.storage);
  auto settings = file.Read(bn::reader::kSettingsPath);
  if (!settings) {
    FAIL() << "no settings read";
  }
  settings->margin = 100;
  ASSERT_EQ(file.Write(bn::reader::kSettingsPath, *settings), bn::core::SlotStatus::kOk);
  fixture.StartAgain();
  EXPECT_EQ(fixture.viewer->Margin(), 60);
  ASSERT_TRUE(fixture.ChooseText("Size", "Small"));
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  const auto saved = file.Read(bn::reader::kSettingsPath);
  if (!saved) {
    FAIL() << "no settings read";
  }
  EXPECT_EQ(saved->margin, 100);
}

TEST(BookViewer, SavesItsSettingsOnlyWhenTheyChange) {
  Fixture fixture;
  fixture.Book("book", {Short(30)});
  fixture.Start();
  fixture.Settle();
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  // The card has no settings yet, so the viewer saves them once at the first
  // page.
  EXPECT_EQ(fixture.LinesThatBegin("book: its settings are saved").size(), 1U) << fixture.AllLines();
  for (int page = 0; page < 3; ++page) {
    fixture.Go(Button::kDown);
    fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  }
  EXPECT_EQ(fixture.LinesThatBegin("book: its settings are saved").size(), 1U) << fixture.AllLines();
  ASSERT_TRUE(fixture.ChooseText("Size", "Small"));
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  EXPECT_EQ(fixture.LinesThatBegin("book: its settings are saved").size(), 2U) << fixture.AllLines();
}

TEST(BookViewer, KeepsTheAlignmentItIsGivenWhateverItsSettingsKeepButDoesNotSaveIt) {
  Fixture fixture;
  fixture.Book("a", {Short(12)});
  fixture.Book("b", {Short(12)});
  fixture.Start();
  fixture.Settle();
  ASSERT_TRUE(fixture.ChooseText("Alignment", "Justified"));
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  fixture.justification = bn::layout::Justification::kAsTheBook;
  fixture.StartAgain();
  EXPECT_EQ(fixture.viewer->Justification(), bn::layout::Justification::kAsTheBook);
  // The viewer saves another book in the settings, and keeps the alignment that
  // they have.
  ASSERT_TRUE(fixture.Choose({"Library", "b"}));
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  EXPECT_TRUE(fixture.Said("book: its settings are saved")) << fixture.AllLines();
  fixture.justification.reset();
  fixture.StartAgain();
  EXPECT_EQ(fixture.BookPlace(), 1U);
  EXPECT_EQ(fixture.viewer->Justification(), bn::layout::Justification::kJustified);

  // The viewer saves an alignment that the reader chooses in the menu, even if
  // it is the one that the viewer was given.
  fixture.justification = bn::layout::Justification::kAsTheBook;
  fixture.StartAgain();
  ASSERT_TRUE(fixture.ChooseText("Alignment", "As in the book", true));
  for (int choices = 0; choices < 3; ++choices) {
    fixture.Press(Button::kRight);  // Around to the same choice.
  }
  fixture.Go(Button::kBack);
  fixture.Go(Button::kBack);
  EXPECT_EQ(fixture.viewer->Justification(), bn::layout::Justification::kAsTheBook);
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  EXPECT_TRUE(fixture.Said("book: its settings are saved")) << fixture.AllLines();
  fixture.justification.reset();
  fixture.StartAgain();
  EXPECT_EQ(fixture.viewer->Justification(), bn::layout::Justification::kAsTheBook);
}

TEST(BookViewer, OpensTheLibraryWhenTheSavedBookIsGone) {
  Fixture fixture;
  fixture.Book("a", {Short(12)});
  fixture.Book("b", {Short(12)});
  fixture.Start();
  fixture.Settle();
  ASSERT_TRUE(fixture.Choose({"Library", "b"}));
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  ASSERT_EQ(fixture.storage.Remove(Fixture::EpubOf("b")), bn::core::StorageStatus::kOk);
  fixture.openFirst = false;
  fixture.StartAgain();
  EXPECT_NE(fixture.switcher->Library(), nullptr);
  EXPECT_FALSE(fixture.viewer->HasPage());
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  EXPECT_FALSE(fixture.Said("book: its settings are saved"));
}

TEST(BookViewer, SavesTheLastShownPlaceAndItsTypefaceWhileThePanelIsDown) {
  Fixture fixture;
  fixture.Book("book", {Short(60)});
  fixture.Start();
  fixture.Settle();
  fixture.Wait(BookViewer::kSaveAfterUs);
  ASSERT_TRUE(fixture.ChooseText("Typeface", "Sans"));
  fixture.Go(Button::kDown);
  const std::string shown = fixture.Where();
  ASSERT_NE(shown, fixture.LeftAt("book"));

  // The write of the next page to the panel fails before the place of this page
  // is due.
  fixture.display.failWrites = true;
  fixture.Go(Button::kDown);
  ASSERT_TRUE(fixture.Said("book: the panel failed: the next press starts it again")) << fixture.AllLines();
  EXPECT_NE(fixture.LeftAt("book"), shown);
  fixture.Wait(BookViewer::kSaveAfterUs);
  EXPECT_EQ(fixture.LeftAt("book"), shown);
  bn::reader::SettingsFile file(fixture.storage);
  const auto kept = file.Read(bn::reader::kSettingsPath);
  if (!kept) {
    FAIL() << "no settings read";
  }
  EXPECT_EQ(kept->kind, bn::draw::FaceRole::kSans);
  const int writes = fixture.storage.writes;
  fixture.Wait(BookViewer::kSaveAfterUs);
  EXPECT_EQ(fixture.storage.writes, writes);
}

TEST(BookViewer, NeitherReadsNorSavesItsSettingsOnATour) {
  Fixture fixture;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  ASSERT_TRUE(fixture.ChooseText("Size", "Small"));
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  const auto saved = fixture.storage.entries.at(std::string(bn::reader::kSettingsPath)).durable;

  fixture.tour = true;
  fixture.StartAgain();
  fixture.Wait(5'000'000);
  EXPECT_EQ(fixture.viewer->Size(), BookViewer::kFirstSize);
  EXPECT_FALSE(fixture.Said("book: its settings are")) << fixture.AllLines();
  EXPECT_EQ(fixture.storage.entries.at(std::string(bn::reader::kSettingsPath)).durable, saved);
}

TEST(BookViewer, StartsAsItAlwaysHasWhereTheCardHasNoSettingsOrTheyCannotBeRead) {
  Fixture fixture;
  fixture.Book("a", {Short(12)});
  fixture.Book("b", {Short(12)});
  fixture.storage.Put(std::string(bn::reader::kSettingsPath), std::vector<std::uint8_t>(1024, 0x77));
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.BookPlace(), 0U);
  EXPECT_EQ(fixture.viewer->Size(), BookViewer::kFirstSize);
  EXPECT_EQ(fixture.viewer->Role(), bn::draw::FaceRole::kSerif);
  EXPECT_EQ(fixture.viewer->Justification(), bn::layout::Justification::kRagged);
  EXPECT_FALSE(fixture.Said("book: its settings are read")) << fixture.AllLines();

  // The card fails to read the settings.
  fixture.storage.failReads = true;
  fixture.Stop();
  fixture.sink.received.clear();
  fixture.Start();
  fixture.storage.failReads = false;
  EXPECT_TRUE(fixture.Said("book: the viewer could not read its settings (failed)")) << fixture.AllLines();
}

TEST(BookViewer, OpensTheSavedBookWithoutListingTheFolder) {
  Fixture fixture;
  fixture.Book("a", {Short(12)});
  fixture.Book("b", {Short(12)});
  fixture.Start();
  fixture.Settle();
  ASSERT_TRUE(fixture.Choose({"Library", "b"}));
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);

  // The viewer opens the saved book even if the card cannot list the folder.
  fixture.storage.failListingAfter = 1;
  fixture.openFirst = false;
  const int listings = fixture.storage.directoryOpens;
  fixture.StartAgain();
  EXPECT_EQ(fixture.switcher->Library(), nullptr);
  ASSERT_TRUE(fixture.viewer->HasPage()) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->BookName(), "b.epub");
  EXPECT_EQ(fixture.storage.directoryOpens, listings);
  EXPECT_EQ(fixture.LinesThatBegin("book: its settings are read").size(), 1U);
  fixture.storage.failListingAfter = -1;
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  EXPECT_FALSE(fixture.Said("book: its settings are saved")) << fixture.AllLines();
}

TEST(BookViewer, ReadsItsSettingsOnceTheCardIsPutBackAfterAStartWithoutIt) {
  Fixture fixture;
  fixture.Book("a", {Short(12)});
  fixture.Book("b", {Short(12)});
  fixture.Start();
  fixture.Settle();
  ASSERT_TRUE(fixture.Choose({"Library", "b"}));
  ASSERT_TRUE(fixture.ChooseText("Size", "Small"));
  ASSERT_TRUE(fixture.ChooseText("Typeface", "Sans"));
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  ASSERT_TRUE(fixture.Said("book: its settings are saved")) << fixture.AllLines();

  // The device starts without the card. After the card is back, Confirm makes
  // the viewer read the settings and open the saved book, in its size and
  // typeface. The viewer has nothing new to save.
  fixture.storage.TakeOut();
  fixture.openFirst = false;
  fixture.StartAgain();
  ASSERT_NE(fixture.switcher->Library(), nullptr);
  fixture.storage.PutBack();
  fixture.Go(Button::kConfirm);
  EXPECT_TRUE(fixture.Said("book: its settings are read: 20 px at 217 ppi, the sans, ragged")) << fixture.AllLines();
  EXPECT_TRUE(fixture.viewer->HasPage()) << fixture.AllLines();
  EXPECT_EQ(fixture.BookPlace(), 1U);
  EXPECT_EQ(fixture.viewer->Size(), 20);
  EXPECT_EQ(fixture.viewer->Role(), bn::draw::FaceRole::kSans);
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  EXPECT_FALSE(fixture.Said("book: its settings are saved")) << fixture.AllLines();

  fixture.openFirst = false;
  fixture.StartAgain();
  EXPECT_EQ(fixture.BookPlace(), 1U);
  EXPECT_EQ(fixture.viewer->Size(), 20);
  EXPECT_EQ(fixture.viewer->Role(), bn::draw::FaceRole::kSans);
}

TEST(BookViewer, SavesNothingOverSettingsItCouldNotReadUntilTheReaderChoosesInTheMenu) {
  Fixture fixture;
  fixture.Book("a", {Short(12)});
  fixture.Book("b", {Short(12)});
  fixture.Start();
  fixture.Settle();
  ASSERT_TRUE(fixture.Choose({"Library", "b"}));
  ASSERT_TRUE(fixture.ChooseText("Size", "Small"));
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  ASSERT_TRUE(fixture.Said("book: its settings are saved")) << fixture.AllLines();
  // Starts the viewer while the card fails to read the settings. The card then
  // works again.
  const auto startFailing = [&fixture] {
    fixture.storage.failReads = true;
    fixture.Stop();
    fixture.sink.received.clear();
    fixture.Start();
    fixture.storage.failReads = false;
    fixture.Settle();
  };

  // The viewer opens the first book in the first size, and does not save them
  // in the settings.
  startFailing();
  EXPECT_TRUE(fixture.Said("book: the viewer could not read its settings (failed)")) << fixture.AllLines();
  EXPECT_EQ(fixture.BookPlace(), 0U);
  EXPECT_EQ(fixture.viewer->Size(), BookViewer::kFirstSize);
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  EXPECT_FALSE(fixture.Said("book: its settings are saved")) << fixture.AllLines();
  fixture.StartAgain();
  EXPECT_EQ(fixture.BookPlace(), 1U);
  EXPECT_EQ(fixture.viewer->Size(), 20);

  // The viewer saves what the reader then chooses in the menu.
  startFailing();
  ASSERT_TRUE(fixture.ChooseText("Alignment", "Justified"));
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  EXPECT_TRUE(fixture.Said("book: its settings are saved")) << fixture.AllLines();
  fixture.StartAgain();
  EXPECT_EQ(fixture.BookPlace(), 0U);
  EXPECT_EQ(fixture.viewer->Size(), BookViewer::kFirstSize);
  EXPECT_EQ(fixture.viewer->Justification(), bn::layout::Justification::kJustified);

  // The viewer also saves a sleep screen that the reader chooses.
  startFailing();
  ASSERT_TRUE(fixture.Choose({"Sleep screen", "A plain page"}));
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  EXPECT_TRUE(fixture.Said("book: its settings are saved")) << fixture.AllLines();
  fixture.StartAgain();
  EXPECT_EQ(fixture.viewer->SleepScreenChosen(), SleepScreen::kPlain);
}

// ---- The light ----

// Opens the menu's Light page in a viewer that has a light.
void OpenLight(Fixture& fixture) {
  ASSERT_TRUE(fixture.Choose({"Light"}, true)) << fixture.AllLines();
  ASSERT_TRUE(fixture.viewer->LightOpen()) << fixture.AllLines();
}

// Sends a finger's event of `kind` at the pixel `x`, `y`, rounded up to the
// next thousandth of the page.
void FingerAt(Fixture& fixture, std::int32_t x, std::int32_t y, InputEventKind kind) {
  const std::int32_t width = fixture.viewer->PageWidth();
  const std::int32_t height = fixture.viewer->PageHeight();
  fixture.Touch(static_cast<std::uint16_t>(((x * 1000) + width - 1) / width),
                static_cast<std::uint16_t>(((y * 1000) + height - 1) / height), kind);
}

TEST(BookViewer, TouchAdjustsAllFourMarginsWithoutMovingTheControls) {
  Fixture fixture;
  fixture.buttonRow = false;
  fixture.Book("book", {Short(50)});
  fixture.Start();
  fixture.Settle();
  fixture.SwipeDown();
  fixture.Settle();
  fixture.TouchItem(0);
  fixture.Settle();
  ASSERT_TRUE(fixture.viewer->TextOpen());
  ASSERT_EQ(fixture.viewer->ShownPageSpots().count, 4U);
  const auto row = fixture.viewer->ShownPageSpots().rows[3];
  const int y = (row.top + row.bottom) / 2;
  ASSERT_GT(row.buttonGap, 0);
  FingerAt(fixture, row.from, y, InputEventKind::kTouch);
  FingerAt(fixture, row.to, y, InputEventKind::kTouchMove);
  EXPECT_EQ(fixture.viewer->Margin(), 24);
  FingerAt(fixture, row.to, y, InputEventKind::kTouchLift);
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->Margin(), 60);
  EXPECT_EQ(fixture.viewer->ShownMenuText(3).value, "60 px");
  EXPECT_EQ(fixture.viewer->ShownPageSpots().rows[3].from, row.from);
  EXPECT_EQ(fixture.viewer->ShownPageSpots().rows[3].to, row.to);
  const auto tap = [&](int x) {
    FingerAt(fixture, x, y, InputEventKind::kTouch);
    FingerAt(fixture, x, y, InputEventKind::kTouchLift);
    fixture.Settle();
  };
  tap(1);
  EXPECT_EQ(fixture.viewer->Margin(), 59);
  tap(fixture.viewer->PageWidth() - 1);
  EXPECT_EQ(fixture.viewer->Margin(), 60);
  fixture.TouchBack();
  fixture.Settle();
  fixture.TouchBack();
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->Lines().size(), 7U);
  for (const auto& glyph : fixture.viewer->Glyphs()) {
    EXPECT_GE(glyph.x, 60);
    EXPECT_GE(glyph.y, 60);
    EXPECT_LT(glyph.x, fixture.viewer->PageWidth() - 60);
    EXPECT_LT(glyph.y, fixture.viewer->PageHeight() - 60);
  }
}

TEST(BookViewer, HasNoLightInItsMenuOnADeviceWithoutOne) {
  Fixture fixture;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kConfirm);
  ASSERT_EQ(fixture.viewer->ShownMenuCount(), 4U);
  for (std::size_t item = 0; item < 4; ++item) {
    EXPECT_FALSE(fixture.viewer->ShownMenuLabel(item).starts_with("Light"));
  }
  EXPECT_EQ(fixture.viewer->ShownMenuLabel(2), "Reading statistics");
  EXPECT_EQ(fixture.viewer->ShownMenuLabel(3), "Library");
}

TEST(BookViewer, StepsTheLightWithTheButtonsOnItsPageAndGoesBackToTheMenu) {
  bn::test::FakeLight light;
  light.level = 250;  // Position 50.
  Fixture fixture;
  fixture.light = &light;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kConfirm);
  ASSERT_EQ(fixture.viewer->ShownMenuCount(), 5U);
  EXPECT_EQ(fixture.viewer->ShownMenuLabel(2), "Light");
  EXPECT_EQ(fixture.viewer->ShownMenuText(2).value, "50");
  EXPECT_EQ(fixture.viewer->ShownMenuText(2).switchOn, true);
  EXPECT_EQ(fixture.viewer->ShownMenuLabel(3), "Reading statistics");
  fixture.Go(Button::kBack);

  OpenLight(fixture);
  EXPECT_EQ(fixture.viewer->LightShown(), 50);
  EXPECT_TRUE(fixture.Said("book: menu: Light, at 50")) << fixture.AllLines();
  // The page draws one slider.
  EXPECT_EQ(fixture.viewer->ShownPageSpots().count, 1U);
  EXPECT_TRUE(light.sets.empty());

  fixture.Go(Button::kUp);
  EXPECT_EQ(light.level, bn::core::LightAt(55));
  EXPECT_TRUE(fixture.Said("book: light set to 55 by a button")) << fixture.AllLines();
  EXPECT_TRUE(fixture.Said("book: menu: Light, at 55")) << fixture.AllLines();
  fixture.Go(Button::kDown);
  fixture.Go(Button::kLeft);
  EXPECT_EQ(fixture.viewer->LightShown(), 45);
  EXPECT_EQ(light.level, bn::core::LightAt(45));

  // Back returns to the menu, whose Light item shows the new position.
  fixture.Go(Button::kBack);
  EXPECT_FALSE(fixture.viewer->LightOpen());
  ASSERT_TRUE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.viewer->ShownMenuTitle(), "Menu");
  EXPECT_EQ(fixture.viewer->ShownMenuLabel(2), "Light");
  EXPECT_EQ(fixture.viewer->ShownMenuText(2).value, "45");

  // The page opens at the light's current position, which the T5's key may have
  // changed.
  light.level = 0;
  fixture.Go(Button::kConfirm);
  ASSERT_TRUE(fixture.viewer->LightOpen());
  EXPECT_EQ(fixture.viewer->LightShown(), 0);
}

TEST(BookViewer, StepsThroughTheDimmestPositionsAndRestoresTheExactChoice) {
  bn::test::FakeLight light;
  Fixture fixture;
  fixture.buttonRow = false;
  fixture.light = &light;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  OpenLight(fixture);
  const auto row = fixture.viewer->ShownPageSpots().rows[0];
  ASSERT_GT(row.buttonGap, 0);
  const auto tap = [&](int x) {
    const int y = (row.top + row.bottom) / 2;
    FingerAt(fixture, x, y, InputEventKind::kTouch);
    FingerAt(fixture, x, y, InputEventKind::kTouchLift);
  };
  for (int position = 1; position <= 5; ++position) {
    tap(fixture.viewer->PageWidth() - 1);
    EXPECT_EQ(fixture.viewer->LightShown(), position);
  }
  tap(1);
  tap(1);
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->LightShown(), 3);
  EXPECT_EQ(light.level, bn::core::LightAt(3));
  fixture.Go(Button::kBack);
  EXPECT_EQ(fixture.viewer->ShownMenuText(2).value, "3");
  fixture.Go(Button::kBack);
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  fixture.StartAgain();
  OpenLight(fixture);
  EXPECT_EQ(fixture.viewer->LightShown(), 3);
  light.Toggle();
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->LightShown(), 0);
  light.Toggle();
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->LightShown(), 3);
}

TEST(BookViewer, FollowsTheLightShortcutInTheTopListAndOnTheBrightnessSlider) {
  bn::test::FakeLight light;
  light.Set(bn::core::LightAt(60));
  Fixture fixture;
  fixture.light = &light;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kConfirm);
  light.Toggle();
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->ShownMenuText(2).switchOn, false);
  EXPECT_EQ(fixture.viewer->ShownMenuText(2).value, "");
  fixture.Go(Button::kBack);
  OpenLight(fixture);
  light.Toggle();
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->LightShown(), 60);
  EXPECT_TRUE(fixture.Said("book: menu: Light, at 60")) << fixture.AllLines();
  fixture.Go(Button::kUp);
  EXPECT_EQ(light.level, bn::core::LightAt(65));
}

TEST(BookViewer, ReturnsToThePageWithOneRefreshWhenTheReaderTogglesTheLightInTheMenu) {
  bn::test::FakeLight light;
  light.Set(bn::core::LightAt(60));
  Fixture fixture;
  fixture.buttonRow = false;
  fixture.light = &light;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  for (const std::uint16_t level : {std::uint16_t{0}, bn::core::LightAt(60)}) {
    fixture.Go(Button::kConfirm);
    ASSERT_TRUE(fixture.viewer->MenuOpen());
    EXPECT_EQ(fixture.viewer->ShownMenuText(2).switchOn, level == 0);
    const std::size_t refreshes = fixture.display.Count(bn::test::FakeDisplay::Op::kRefresh);
    ASSERT_TRUE(fixture.TouchLightSwitch());
    EXPECT_EQ(light.level, level);
    EXPECT_FALSE(fixture.viewer->MenuOpen());
    EXPECT_EQ(fixture.display.Count(bn::test::FakeDisplay::Op::kRefresh), refreshes + 1);
  }
  EXPECT_TRUE(fixture.Said("in the menu: switch 3")) << fixture.AllLines();
}

TEST(BookViewer, SetsTheLightAtEachMoveOfAFingerAndDrawsItsPageOnlyWhenTheFingerLifts) {
  bn::test::FakeLight light;
  Fixture fixture;
  fixture.buttonRow = false;
  fixture.light = &light;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  OpenLight(fixture);
  const bn::ui::PartSpots::Row row = fixture.viewer->ShownPageSpots().rows[0];
  const std::int32_t y = (row.top + row.bottom) / 2;
  const std::size_t shown = fixture.LinesThatBegin("book: menu: Light").size();

  // The finger lands at the start of the track, where the slider already is,
  // and moves along the track. The light follows each move at once, and the
  // viewer draws nothing while the finger is down.
  FingerAt(fixture, row.from, y, InputEventKind::kTouch);
  fixture.Settle();
  EXPECT_TRUE(light.sets.empty());
  FingerAt(fixture, (row.from + row.to) / 2, y, InputEventKind::kTouchMove);
  EXPECT_GT(light.level, 0);
  EXPECT_EQ(light.level, bn::core::LightAt(fixture.viewer->LightShown()));
  fixture.Settle();
  FingerAt(fixture, row.to + 20, y + 200, InputEventKind::kTouchMove);
  EXPECT_EQ(light.level, bn::core::kLightWhole);
  fixture.Settle();
  EXPECT_EQ(light.sets.size(), 2U);
  EXPECT_EQ(fixture.LinesThatBegin("book: menu: Light").size(), shown) << fixture.AllLines();
  EXPECT_FALSE(fixture.Said("book: light set to")) << fixture.AllLines();

  // The finger lifts a quarter of the way along the track. The viewer logs the
  // light's position and draws the page once.
  FingerAt(fixture, row.from + ((row.to - row.from) / 4), y, InputEventKind::kTouchLift);
  const std::uint8_t lifted = fixture.viewer->LightShown();
  EXPECT_NEAR(lifted, 25, 1);
  EXPECT_EQ(light.level, bn::core::LightAt(lifted));
  fixture.Settle();
  EXPECT_TRUE(fixture.Said("book: light set to " + std::to_string(lifted) + " by a finger")) << fixture.AllLines();
  EXPECT_EQ(fixture.LinesThatBegin("book: menu: Light").size(), shown + 1) << fixture.AllLines();
  EXPECT_TRUE(fixture.Said("book: menu: Light, at " + std::to_string(lifted))) << fixture.AllLines();

  fixture.TouchBack();
  fixture.Settle();
  EXPECT_FALSE(fixture.viewer->LightOpen());
  EXPECT_EQ(fixture.viewer->ShownMenuTitle(), "Menu");
}

TEST(BookViewer, OpensTheLightsPageFromATouchOnItsItemInTheMenu) {
  bn::test::FakeLight light;
  Fixture fixture;
  fixture.buttonRow = false;
  fixture.light = &light;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  fixture.SwipeDown();
  fixture.Settle();
  ASSERT_TRUE(fixture.viewer->MenuOpen());
  fixture.ChooseItem(2);
  EXPECT_TRUE(fixture.viewer->LightOpen()) << fixture.AllLines();
  EXPECT_TRUE(fixture.viewer->ShownPageSpots().Has(bn::ui::PartSpots::Part::kBack));
}

TEST(BookViewer, SwipingBackAcrossBrightnessDoesNotPressMinusOrDragTheSlider) {
  bn::test::FakeLight light;
  light.level = bn::core::LightAt(40);
  Fixture fixture;
  fixture.buttonRow = false;
  fixture.light = &light;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  fixture.SwipeDown();
  fixture.Settle();
  fixture.TouchItem(2);
  fixture.Settle();
  ASSERT_TRUE(fixture.viewer->LightOpen());
  const auto row = fixture.viewer->ShownPageSpots().rows[0];
  const int y = (row.top + row.bottom) / 2;
  FingerAt(fixture, 1, y, InputEventKind::kTouch);
  FingerAt(fixture, 2, y, InputEventKind::kTouchLift);
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->LightShown(), 39);
  const auto sets = light.sets.size();
  FingerAt(fixture, 1, y, InputEventKind::kTouch);
  FingerAt(fixture, row.to, y, InputEventKind::kTouchMove);
  FingerAt(fixture, row.to, y, InputEventKind::kTouchLift);
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->ShownMenuTitle(), "Menu");
  EXPECT_EQ(light.sets.size(), sets);
  EXPECT_EQ(fixture.viewer->ShownMenuText(2).value, "39");
}

TEST(BookViewer, KeepsTheLightInItsSettingsAndSetsItAsItStarts) {
  bn::test::FakeLight light;
  light.level = 300;
  Fixture fixture;
  fixture.light = &light;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  // Without saved settings, the light keeps the level that the device started
  // it with.
  EXPECT_TRUE(light.sets.empty());
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  OpenLight(fixture);
  EXPECT_EQ(fixture.viewer->LightShown(), 55);
  fixture.Go(Button::kDown);
  fixture.Go(Button::kBack);
  fixture.Go(Button::kBack);
  ASSERT_FALSE(fixture.viewer->MenuOpen());
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  EXPECT_EQ(fixture.LinesThatBegin("book: its settings are saved").size(), 2U) << fixture.AllLines();

  // The next start sets the light to the saved position.
  bn::test::FakeLight next;
  fixture.light = &next;
  fixture.StartAgain();
  EXPECT_TRUE(fixture.Said("; the light at 50")) << fixture.AllLines();
  EXPECT_EQ(next.sets, std::vector<std::uint16_t>{bn::core::LightAt(50)});

  // On a device without a light, the viewer keeps the saved position when it
  // saves the settings.
  fixture.light = nullptr;
  fixture.StartAgain();
  ASSERT_TRUE(fixture.ChooseText("Alignment", "Justified"));
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  bn::reader::SettingsFile file(fixture.storage);
  const auto kept = file.Read(bn::reader::kSettingsPath);
  if (!kept) {
    FAIL() << "no settings read";
  }
  EXPECT_EQ(kept->light, std::optional<std::uint8_t>(50));
}

TEST(BookViewer, LeavesTheLightOffWhereTheReaderSwitchedItOffAndTurnsItOnAgainAtTheLevelKept) {
  bn::test::FakeLight light;
  light.level = bn::core::LightAt(50);
  Fixture fixture;
  fixture.buttonRow = false;
  fixture.light = &light;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  // The reader sets the light with its slider, and then turns it off in the
  // menu.
  OpenLight(fixture);
  fixture.Go(Button::kDown);
  fixture.Go(Button::kBack);
  fixture.Go(Button::kBack);
  ASSERT_TRUE(fixture.TouchLightSwitch());
  EXPECT_EQ(light.level, 0);
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  fixture.switcher->Sleep();
  fixture.Settle();
  {
    bn::reader::SettingsFile file(fixture.storage);
    const auto kept = file.Read(bn::reader::kSettingsPath);
    if (!kept) {
      FAIL() << "no settings read";
    }
    EXPECT_EQ(kept->light, std::optional<std::uint8_t>(45));
    EXPECT_EQ(kept->lightOn, std::optional<bool>(false));
  }

  // The next start leaves the light off. The key then turns it on at the saved
  // position, and not at the level for a light that has no position yet.
  bn::test::FakeLight next;
  fixture.light = &next;
  fixture.StartAgain();
  EXPECT_TRUE(fixture.Said("; the light at 45, switched off")) << fixture.AllLines();
  EXPECT_TRUE(next.sets.empty());
  EXPECT_EQ(next.level, 0);
  fixture.Go(Button::kConfirm);
  EXPECT_EQ(fixture.viewer->ShownMenuText(2).switchOn, false);
  fixture.Go(Button::kBack);
  fixture.switcher->LightSwitched(next.Toggle());
  EXPECT_EQ(next.Level(), bn::core::LightAt(45));
  fixture.switcher->Sleep();
  fixture.Settle();

  // After the reader turns the light on again, the next start turns it on.
  bn::test::FakeLight third;
  fixture.light = &third;
  fixture.StartAgain();
  EXPECT_FALSE(fixture.Said("switched off")) << fixture.AllLines();
  EXPECT_EQ(third.sets, std::vector<std::uint16_t>{bn::core::LightAt(45)});
}

TEST(BookViewer, KeepsALightSwitchedOffWhileTheLibraryShowsWhenTheDeviceSleepsThere) {
  bn::test::FakeLight light;
  light.level = bn::core::LightAt(50);
  Fixture fixture;
  fixture.light = &light;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  OpenLight(fixture);
  fixture.Go(Button::kDown);
  fixture.Go(Button::kBack);
  fixture.Go(Button::kBack);
  ASSERT_TRUE(fixture.Choose({"Library"}, true)) << fixture.AllLines();
  ASSERT_NE(fixture.switcher->Library(), nullptr);
  fixture.switcher->LightSwitched(light.Toggle());
  fixture.switcher->Sleep();
  fixture.Settle();

  bn::test::FakeLight next;
  fixture.light = &next;
  fixture.StartAgain();
  EXPECT_TRUE(fixture.Said("; the light at 45, switched off")) << fixture.AllLines();
  EXPECT_TRUE(next.sets.empty());
}

TEST(BookViewer, RetriesASwitchThatFailedToSaveOnTheWayToTheLibrary) {
  bn::test::FakeLight light;
  Fixture fixture;
  fixture.light = &light;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  fixture.switcher->LightSwitched(light.Toggle());
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  ASSERT_TRUE(fixture.Said("book: its settings are saved"));

  fixture.switcher->LightSwitched(light.Toggle());
  fixture.storage.failWrites = bn::core::StorageStatus::kFailed;
  ASSERT_TRUE(fixture.Choose({"Library"}, true));
  ASSERT_NE(fixture.switcher->Library(), nullptr);
  ASSERT_TRUE(fixture.Said("could not save its settings"));
  fixture.storage.failWrites = bn::core::StorageStatus::kOk;
  fixture.switcher->Sleep();
  fixture.Settle();

  bn::test::FakeLight next;
  fixture.light = &next;
  fixture.StartAgain();
  EXPECT_EQ(next.Level(), 0);
  EXPECT_TRUE(fixture.Said("switched off")) << fixture.AllLines();
}

TEST(BookViewer, AFailedWarmthChangeDoesNotSwitchOffTheSavedLight) {
  bn::test::FakeLight light;
  light.warm = true;
  Fixture fixture;
  fixture.light = &light;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  fixture.switcher->LightSwitched(light.Toggle());
  const auto level = light.Level();
  ASSERT_GT(level, 0);
  OpenLight(fixture);
  fixture.Go(Button::kDown);
  fixture.Go(Button::kLeft);
  ASSERT_EQ(light.warmth, 45);
  // An A4 cuts the power to the light if the driver cannot set the mix of
  // colors.
  light.level = 0;
  fixture.Go(Button::kBack);
  fixture.Go(Button::kBack);
  fixture.switcher->Sleep();
  fixture.Settle();

  bn::test::FakeLight next;
  next.warm = true;
  fixture.light = &next;
  fixture.StartAgain();
  EXPECT_EQ(next.Level(), bn::core::LightAt(bn::core::LightPosition(level)));
  EXPECT_EQ(next.Warmth(), 45);
}

TEST(BookViewer, KeepsTheLightsWarmthInItsSettingsAndSetsItAsItStarts) {
  bn::test::FakeLight light;
  light.level = 250;  // Position 50.
  light.warm = true;
  Fixture fixture;
  fixture.light = &light;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  // Without saved settings, the warmth stays as the device started it.
  EXPECT_TRUE(light.warmths.empty());
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  OpenLight(fixture);
  EXPECT_TRUE(fixture.Said("book: menu: Light, at 50, warmth 50")) << fixture.AllLines();
  // The page has two sliders. Down marks Warmth, and Left lowers it.
  EXPECT_EQ(fixture.viewer->ShownPageSpots().count, 2U);
  fixture.Go(Button::kDown);
  fixture.Go(Button::kLeft);
  EXPECT_EQ(light.warmth, 45);
  EXPECT_TRUE(light.sets.empty());
  EXPECT_TRUE(fixture.Said("book: warmth set to 45 by a button")) << fixture.AllLines();
  fixture.Go(Button::kBack);
  fixture.Go(Button::kBack);
  ASSERT_FALSE(fixture.viewer->MenuOpen());
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  EXPECT_EQ(fixture.LinesThatBegin("book: its settings are saved").size(), 2U) << fixture.AllLines();

  // The next start sets the saved warmth. The reader never changed the
  // brightness, so the settings have none, and the light keeps its level.
  bn::test::FakeLight next;
  next.warm = true;
  fixture.light = &next;
  fixture.StartAgain();
  EXPECT_TRUE(fixture.Said("; the light's warmth at 45")) << fixture.AllLines();
  EXPECT_EQ(next.warmths, std::vector<std::uint8_t>{45});
  EXPECT_TRUE(next.sets.empty());

  // On a device whose light has one color, the viewer keeps the saved warmth
  // when it saves the settings.
  bn::test::FakeLight plain;
  fixture.light = &plain;
  fixture.StartAgain();
  ASSERT_TRUE(fixture.ChooseText("Alignment", "Justified"));
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  bn::reader::SettingsFile file(fixture.storage);
  const auto kept = file.Read(bn::reader::kSettingsPath);
  if (!kept) {
    FAIL() << "no settings read";
  }
  EXPECT_EQ(kept->warmth, std::optional<std::uint8_t>(45));
}

// ---- The vibration ----

TEST(BookViewer, KeepsTheVibrationInItsSettingsAndTurnsItOnOrOffAsItStarts) {
  bn::test::FakeHaptics haptics;
  Fixture fixture;
  fixture.haptics = &haptics;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  // Without saved settings, the vibration stays as the device started it.
  EXPECT_TRUE(haptics.sets.empty());
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  ASSERT_TRUE(fixture.Choose({"Vibration", "Off"})) << fixture.AllLines();
  EXPECT_FALSE(haptics.on);
  EXPECT_TRUE(fixture.Said("book: vibration chosen: off")) << fixture.AllLines();
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  EXPECT_EQ(fixture.LinesThatBegin("book: its settings are saved").size(), 2U) << fixture.AllLines();

  // The next start turns the vibration off, as saved.
  bn::test::FakeHaptics next;
  fixture.haptics = &next;
  fixture.StartAgain();
  EXPECT_TRUE(fixture.Said("; vibration off")) << fixture.AllLines();
  EXPECT_EQ(next.sets, std::vector<bool>{false});

  // On a device without a motor, the viewer keeps the saved choice when it
  // saves the settings.
  fixture.haptics = nullptr;
  fixture.StartAgain();
  ASSERT_TRUE(fixture.ChooseText("Alignment", "Justified"));
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  bn::reader::SettingsFile file(fixture.storage);
  const auto kept = file.Read(bn::reader::kSettingsPath);
  if (!kept) {
    FAIL() << "no settings read";
  }
  EXPECT_EQ(kept->vibration, std::optional<bool>(false));
}

}  // namespace
