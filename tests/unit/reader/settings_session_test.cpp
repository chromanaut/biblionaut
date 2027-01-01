#include "settings/settings_session.h"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "books/card_paths.h"
#include "books/library_place.h"
#include "core/light.h"
#include "core/slot_file.h"
#include "core/storage.h"
#include "core/trace_stream.h"
#include "draw/font.h"
#include "layout/reading_choices.h"
#include "light_fakes.h"
#include "settings/reader_settings.h"
#include "settings/settings_file.h"
#include "storage_fakes.h"
#include "stream_fakes.h"
#include "trace_fakes.h"

namespace {

using bn::layout::Justification;
using bn::reader::kSettingsPath;
using bn::reader::LibraryPlace;
using bn::reader::ReaderSettings;
using bn::reader::SettingsFile;
using bn::reader::SettingsSession;
using bn::reader::SleepScreen;

// Returns the settings in use in a viewer that shows a book in the sans. The
// reader has not chosen a size.
ReaderSettings InForce(Justification justification = Justification::kRagged) {
  ReaderSettings settings;
  settings.kind = bn::draw::FaceRole::kSans;
  settings.justification = justification;
  EXPECT_TRUE(settings.SetBook("/books/a.epub"));
  return settings;
}

// Calls SaveBook() with the choices in `now`, as the book viewer does.
void Save(SettingsSession& session, const ReaderSettings& now) {
  bn::layout::ReadingChoices choices;
  choices.kind = now.kind;
  choices.justification = now.justification;
  session.SaveBook(now.Book(), choices);
}

struct Fixture {
  Fixture() { EXPECT_EQ(storage.Start(), bn::core::StorageStatus::kOk); }

  // Reads the settings on the card without the session.
  std::optional<ReaderSettings> OnCard() {
    SettingsFile file(storage);
    const std::expected<ReaderSettings, bn::core::SlotStatus> read = file.Read(kSettingsPath);
    return read ? std::optional(*read) : std::nullopt;
  }
  // Writes settings to the card, as an earlier run would have.
  void Leave(const ReaderSettings& settings) {
    ASSERT_EQ(bn::core::MakeDirectories(storage, bn::reader::kReaderFolder), bn::core::StorageStatus::kOk);
    SettingsFile file(storage);
    ASSERT_EQ(file.Write(kSettingsPath, settings), bn::core::SlotStatus::kOk);
  }
  // Returns how many lines in the log begin with `text`.
  int Logged(std::string_view text) const {
    int lines = 0;
    for (const bn::test::StreamItem& item : bn::test::ParseStream(sink.received)) {
      lines += item.Text().starts_with(text) ? 1 : 0;
    }
    return lines;
  }

  bn::test::FakeStorage storage;
  bn::test::TraceFixture<64> trace;
  bn::test::FakeSink sink;
  bn::core::TraceStream stream{trace.tracer, sink};
  SettingsSession session{storage, trace.clock, stream};
};

TEST(SettingsSession, SavesWhatIsInForceWithTheSleepScreenLightWarmthAndVibrationThatTheReaderChose) {
  Fixture f;
  EXPECT_FALSE(f.session.Read());
  EXPECT_TRUE(f.session.Known());  // The card has no settings that a save could replace.
  f.session.Device().ChooseSleepScreen(SleepScreen::kBand);
  f.session.Device().ChooseLight(40);
  f.session.Device().ChooseWarmth(70);
  f.session.Device().ChooseVibration(false);
  Save(f.session, InForce());
  ReaderSettings want = InForce();
  want.sleepScreen = SleepScreen::kBand;
  want.light = 40;
  want.warmth = 70;
  want.vibration = false;
  EXPECT_EQ(f.OnCard(), want);

  SettingsSession next(f.storage, f.trace.clock, f.stream);
  ASSERT_TRUE(next.Read());
  EXPECT_EQ(next.SavedBook(), want.Book());
  EXPECT_EQ(next.Device().SleepScreenChosen(), SleepScreen::kBand);
}

TEST(SettingsSession, SavesOnlyWhatDiffersFromWhatTheCardHas) {
  Fixture f;
  f.Leave(InForce());
  ASSERT_TRUE(f.session.Read());
  Save(f.session, InForce());
  EXPECT_EQ(f.Logged("book: its settings are saved"), 0);
  Save(f.session, InForce(Justification::kJustified));
  EXPECT_EQ(f.Logged("book: its settings are saved"), 1);
  Save(f.session, InForce(Justification::kJustified));
  EXPECT_EQ(f.Logged("book: its settings are saved"), 1);
}

TEST(SettingsSession, SavesNothingOverSettingsItCouldNotReadUntilTheReaderChooses) {
  Fixture f;
  f.Leave(InForce());
  f.storage.failReads = true;
  EXPECT_FALSE(f.session.Read());
  EXPECT_FALSE(f.session.Known());
  EXPECT_EQ(f.Logged("book: the viewer could not read its settings ("), 1);
  f.storage.failReads = false;
  Save(f.session, InForce(Justification::kJustified));
  EXPECT_EQ(f.OnCard(), InForce());
  f.session.Chosen();
  Save(f.session, InForce(Justification::kJustified));
  EXPECT_EQ(f.OnCard(), InForce(Justification::kJustified));
}

TEST(SettingsSession, SavesWhateverTheReaderChoosesOverSettingsItCouldNotRead) {
  struct Choice {
    const char* what = nullptr;
    void (*choose)(SettingsSession& session) = nullptr;
    // The expected settings after the choice.
    SleepScreen sleepScreen = SleepScreen::kCover;
    std::optional<std::uint8_t> light = std::nullopt;
    std::optional<bool> vibration = std::nullopt;
    std::optional<std::uint8_t> warmth = std::nullopt;
  };
  const std::array<Choice, 6> choices{{
      {.what = "a size, a typeface or a book", .choose = [](SettingsSession& session) { session.Chosen(); }},
      {.what = "an alignment", .choose = [](SettingsSession& session) { session.ChooseJustification(); }},
      {.what = "a sleep screen",
       .choose = [](SettingsSession& session) { session.Device().ChooseSleepScreen(SleepScreen::kPlain); },
       .sleepScreen = SleepScreen::kPlain},
      {.what = "the light", .choose = [](SettingsSession& session) { session.Device().ChooseLight(40); }, .light = 40},
      {.what = "the vibration",
       .choose = [](SettingsSession& session) { session.Device().ChooseVibration(true); },
       .vibration = true},
      {.what = "the light's warmth",
       .choose = [](SettingsSession& session) { session.Device().ChooseWarmth(70); },
       .warmth = 70},
  }};
  for (const Choice& choice : choices) {
    SCOPED_TRACE(choice.what);
    Fixture f;
    f.Leave(InForce());
    f.storage.failReads = true;
    EXPECT_FALSE(f.session.Read());
    EXPECT_FALSE(f.session.Known());
    f.storage.failReads = false;
    choice.choose(f.session);
    Save(f.session, InForce(Justification::kJustified));
    ReaderSettings want = InForce(Justification::kJustified);
    want.sleepScreen = choice.sleepScreen;
    want.light = choice.light;
    want.vibration = choice.vibration;
    want.warmth = choice.warmth;
    EXPECT_EQ(f.OnCard(), want);
  }
}

TEST(SettingsSession, KeepsItsOwnAlignmentWhereOneWasGivenForTheRunUntilTheReaderChoosesOne) {
  Fixture f;
  f.Leave(InForce(Justification::kAsTheBook));
  f.session.GiveJustification(Justification::kJustified);
  ASSERT_TRUE(f.session.Read());
  ReaderSettings now = InForce(Justification::kJustified);
  now.bodySize = {40, 217};
  f.session.UseSizeDensity(217);
  f.session.ChooseSize(40);
  Save(f.session, now);
  ReaderSettings want = InForce(Justification::kAsTheBook);
  want.bodySize = now.bodySize;
  EXPECT_EQ(f.OnCard(), want);
  f.session.ChooseJustification();
  Save(f.session, now);
  EXPECT_EQ(f.OnCard(), now);
}

TEST(SettingsSession, KeepsLeftForAnAlignmentGivenForTheRunWhereTheCardHasNoSettings) {
  Fixture f;
  f.session.GiveJustification(Justification::kJustified);
  EXPECT_FALSE(f.session.Read());
  Save(f.session, InForce(Justification::kJustified));
  EXPECT_EQ(f.OnCard(), InForce(Justification::kRagged));
}

// ---- The front light ----

// Returns settings with these values for the light.
ReaderSettings WithLight(std::optional<std::uint8_t> position, std::optional<bool> on = std::nullopt,
                         std::optional<std::uint8_t> warmth = std::nullopt) {
  ReaderSettings settings = InForce();
  settings.light = position;
  settings.lightOn = on;
  settings.warmth = warmth;
  return settings;
}

TEST(SettingsSession, SetsTheLightToTheWarmthAndThePositionKeptAsItReadsTheSettings) {
  Fixture f;
  f.Leave(WithLight(50, std::nullopt, 30));
  bn::test::FakeLight light;
  light.warm = true;
  f.session.Device().UseLight(&light);
  ASSERT_TRUE(f.session.Read());
  EXPECT_EQ(light.warmths, std::vector<std::uint8_t>{30});
  EXPECT_EQ(light.sets, std::vector<std::uint16_t>{bn::core::LightAt(50)});
  // A light that was on also comes on at its position.
  Fixture on;
  on.Leave(WithLight(50, true));
  bn::test::FakeLight lit;
  on.session.Device().UseLight(&lit);
  ASSERT_TRUE(on.session.Read());
  EXPECT_EQ(lit.sets, std::vector<std::uint16_t>{bn::core::LightAt(50)});
  // The settings have no position, so the light stays as the device started it.
  // The session sets no warmth on a light of one color.
  Fixture none;
  none.Leave(WithLight(std::nullopt, std::nullopt, 30));
  bn::test::FakeLight plain;
  plain.level = 300;
  none.session.Device().UseLight(&plain);
  ASSERT_TRUE(none.session.Read());
  EXPECT_TRUE(plain.warmths.empty());
  EXPECT_TRUE(plain.sets.empty());
}

TEST(SettingsSession, LeavesTheLightOffWhereItWasSwitchedOffAndHasItComeOnAtThePositionKept) {
  Fixture f;
  f.Leave(WithLight(45, false));
  bn::test::FakeLight light;
  f.session.Device().UseLight(&light);
  ASSERT_TRUE(f.session.Read());
  EXPECT_EQ(f.Logged("book: its settings are read: the sans, ragged; asleep, the cover; "
                     "the light at 45, switched off"),
            1);
  EXPECT_TRUE(light.sets.empty());
  EXPECT_EQ(light.level, 0);
  EXPECT_EQ(light.Toggle(), bn::core::LightAt(45));

  // This device starts with its light on, so the session turns it off.
  Fixture started;
  started.Leave(WithLight(45, false));
  bn::test::FakeLight lit;
  lit.level = 300;
  started.session.Device().UseLight(&lit);
  ASSERT_TRUE(started.session.Read());
  EXPECT_EQ(lit.level, 0);
  EXPECT_EQ(lit.Toggle(), bn::core::LightAt(45));

  // The settings have no position, so the light comes on at its first level.
  Fixture bare;
  bare.Leave(WithLight(std::nullopt, false));
  bn::test::FakeLight unset;
  bare.session.Device().UseLight(&unset);
  ASSERT_TRUE(bare.session.Read());
  EXPECT_EQ(bare.Logged("book: its settings are read: the sans, ragged; asleep, the cover; "
                        "the light switched off"),
            1);
  EXPECT_EQ(unset.Toggle(), bn::core::kFirstLightLevel);
}

TEST(SettingsSession, KeepsTheSwitchThatTheKeyOrMenuReports) {
  Fixture f;
  f.Leave(WithLight(45));
  bn::test::FakeLight light;
  f.session.Device().UseLight(&light);
  ASSERT_TRUE(f.session.Read());
  // The reader has not switched the light, so there is nothing to save.
  Save(f.session, InForce());
  EXPECT_EQ(f.OnCard(), WithLight(45));
  // The next save after a switch records that the light is off, and its
  // position.
  f.session.Device().LightSwitched(light.Toggle());
  Save(f.session, InForce());
  EXPECT_EQ(f.OnCard(), WithLight(45, false));
  Save(f.session, InForce());
  EXPECT_EQ(f.Logged("book: its settings are saved"), 1);
  // The reader turns the light on again.
  f.session.Device().LightSwitched(light.Toggle());
  Save(f.session, InForce());
  EXPECT_EQ(f.OnCard(), WithLight(45, true));
}

TEST(SettingsSession, KeepsTheLevelThatALightCameOnAtWhereThePositionKeptDoesNotGiveIt) {
  // The reader turns the light on with the key, and has never used the slider.
  Fixture f;
  bn::test::FakeLight light;
  f.session.Device().UseLight(&light);
  EXPECT_FALSE(f.session.Read());
  Save(f.session, InForce());
  EXPECT_EQ(f.OnCard(), InForce());
  f.session.Device().LightSwitched(light.Toggle());
  EXPECT_EQ(light.Level(), bn::core::kFirstLightLevel);
  Save(f.session, InForce());
  const std::uint8_t position = bn::core::LightPosition(bn::core::kFirstLightLevel);
  EXPECT_EQ(f.OnCard(), WithLight(position, true));

  // The next start turns the light on at that level. After the key turns it
  // off, it stays off at the following start.
  SettingsSession next(f.storage, f.trace.clock, f.stream);
  bn::test::FakeLight second;
  next.Device().UseLight(&second);
  ASSERT_TRUE(next.Read());
  EXPECT_EQ(second.sets, std::vector<std::uint16_t>{bn::core::LightAt(position)});
  next.Device().LightSwitched(second.Toggle());
  Save(next, InForce());
  SettingsSession last(f.storage, f.trace.clock, f.stream);
  bn::test::FakeLight third;
  last.Device().UseLight(&third);
  ASSERT_TRUE(last.Read());
  EXPECT_TRUE(third.sets.empty());
}

TEST(SettingsSession, ASliderMovesAKeptSwitchAndKeepsNoneWhereTheSettingsKeepNone) {
  Fixture f;
  bn::test::FakeLight light;
  f.session.Device().UseLight(&light);
  EXPECT_FALSE(f.session.Read());
  // The menu sets the light first, and then calls ChooseLight().
  light.Set(bn::core::LightAt(40));
  f.session.Device().ChooseLight(40);
  Save(f.session, InForce());
  EXPECT_EQ(f.OnCard(), WithLight(40));
  light.Set(0);
  f.session.Device().ChooseLight(0);
  Save(f.session, InForce());
  EXPECT_EQ(f.OnCard(), WithLight(0));
  // After the first switch, a position of 0 means off, and any other means on.
  f.session.Device().LightSwitched(light.Toggle());
  Save(f.session, InForce());
  EXPECT_EQ(f.OnCard(), WithLight(40, true));
  light.Set(0);
  f.session.Device().ChooseLight(0);
  Save(f.session, InForce());
  EXPECT_EQ(f.OnCard(), WithLight(0, false));
  light.Set(bn::core::LightAt(25));
  f.session.Device().ChooseLight(25);
  Save(f.session, InForce());
  EXPECT_EQ(f.OnCard(), WithLight(25, true));
}

TEST(SettingsSession, SavesASwitchOfTheLightOverWhatTheCardHasWhenAskedTo) {
  Fixture f;
  f.Leave(WithLight(45));
  bn::test::FakeLight light;
  f.session.Device().UseLight(&light);
  ASSERT_TRUE(f.session.Read());
  f.session.SavePending();
  EXPECT_EQ(f.Logged("book: its settings are saved"), 0);
  f.session.Device().LightSwitched(light.Toggle());
  f.session.SavePending();
  EXPECT_EQ(f.Logged("book: its settings are saved"), 1);
  EXPECT_EQ(f.OnCard(), WithLight(45, false));

  // A device without a light, and then a card without settings.
  Fixture dark;
  dark.Leave(InForce());
  ASSERT_TRUE(dark.session.Read());
  dark.session.SavePending();
  EXPECT_EQ(dark.Logged("book: its settings are saved"), 0);
  Fixture fresh;
  bn::test::FakeLight unset;
  fresh.session.Device().UseLight(&unset);
  EXPECT_FALSE(fresh.session.Read());
  fresh.session.Device().LightSwitched(unset.Toggle());
  fresh.session.SavePending();
  EXPECT_FALSE(fresh.OnCard().has_value());
  Save(fresh.session, InForce());
  EXPECT_EQ(fresh.OnCard(), WithLight(bn::core::LightPosition(bn::core::kFirstLightLevel), true));
}

TEST(SettingsSession, SavesAChoiceBeforeAnyBookIsOpenWithoutChoosingASize) {
  Fixture f;
  EXPECT_FALSE(f.session.Read());
  // A press of the light's key is not a choice, so nothing is saved.
  f.session.Device().LightSwitched(0);
  f.session.SavePending();
  EXPECT_FALSE(f.OnCard());
  f.session.Device().ChooseSleepScreen(SleepScreen::kPlain);
  f.session.SavePending();
  ReaderSettings want;
  want.sleepScreen = SleepScreen::kPlain;
  want.lightOn = false;
  EXPECT_EQ(f.OnCard(), want);
  f.session.SavePending();
  EXPECT_EQ(f.Logged("book: its settings are saved"), 1);
  // The choice remains after a book opens. The typeface stays the serif of the
  // first record, because the reader has not chosen one.
  Save(f.session, InForce());
  want = InForce();
  want.kind = bn::draw::FaceRole::kSerif;
  want.sleepScreen = SleepScreen::kPlain;
  want.lightOn = false;
  EXPECT_EQ(f.OnCard(), want);

  // The choices of another card.
  Fixture other;
  EXPECT_FALSE(other.session.Read());
  other.session.Device().ChooseSleepScreen(SleepScreen::kPlain);
  other.session.ForgetCard();
  other.session.SavePending();
  EXPECT_FALSE(other.OnCard());
}

TEST(SettingsSession, SavesThatTheDeviceSleptInTheLibraryUntilTheNextSaveOfABook) {
  Fixture f;
  f.Leave(InForce());
  ASSERT_TRUE(f.session.Read());
  EXPECT_FALSE(f.session.SleptInLibrary());
  EXPECT_EQ(f.session.SavedPart(), "");
  EXPECT_EQ(f.session.SavedLibraryPlace(), LibraryPlace{});
  LibraryPlace place{.read = 7, .row = 2};
  place.SetName("Emma.epub");
  f.session.SaveAsleepInLibrary("Loomings", place);
  ReaderSettings want = InForce();
  want.inLibrary = true;
  want.SetPart("Loomings");
  want.libraryPlace = place;
  EXPECT_EQ(f.OnCard(), want);

  // The next start reads that the device slept in the library. A choice in the
  // library and another sleep there do not change that.
  SettingsSession next(f.storage, f.trace.clock, f.stream);
  ASSERT_TRUE(next.Read());
  EXPECT_TRUE(next.SleptInLibrary());
  EXPECT_EQ(next.SavedPart(), "Loomings");
  EXPECT_EQ(next.SavedLibraryPlace(), place);
  next.SaveAsleepInLibrary(next.SavedPart(), place);
  EXPECT_EQ(f.Logged("book: its settings are saved"), 1) << "the card has it already";
  next.SaveAsleepInLibrary("The Carpet-Bag", place);
  EXPECT_EQ(f.Logged("book: its settings are saved"), 2) << "another part";
  want.SetPart("The Carpet-Bag");
  EXPECT_EQ(f.OnCard(), want);
  next.SaveAsleepInLibrary("The Carpet-Bag", {.row = 1});
  EXPECT_EQ(f.Logged("book: its settings are saved"), 3) << "another page";
  want.libraryPlace = {.row = 1};
  EXPECT_EQ(f.OnCard(), want);
  next.Device().ChooseSleepScreen(SleepScreen::kBand);
  next.SavePending();
  want.sleepScreen = SleepScreen::kBand;
  EXPECT_EQ(f.OnCard(), want);

  Save(next, InForce());
  EXPECT_FALSE(next.SleptInLibrary());
  EXPECT_EQ(next.SavedPart(), "");
  EXPECT_EQ(next.SavedLibraryPlace(), LibraryPlace{});
  want.inLibrary = false;
  want.SetPart("");
  want.libraryPlace = {};
  EXPECT_EQ(f.OnCard(), want);
}

TEST(SettingsSession, SavesNoSleepInTheLibraryWhereTheSettingsNameNoBook) {
  Fixture f;
  EXPECT_FALSE(f.session.Read());
  f.session.SaveAsleepInLibrary("Loomings", {.row = 1});
  EXPECT_FALSE(f.OnCard()) << "a card without settings stays as it is";
  f.session.Device().ChooseSleepScreen(SleepScreen::kPlain);
  f.session.SaveAsleepInLibrary("Loomings", {.row = 1});
  f.session.SaveAsleepInLibrary("Loomings", {.row = 1});
  ReaderSettings want;
  want.sleepScreen = SleepScreen::kPlain;
  EXPECT_EQ(f.OnCard(), want);
  EXPECT_EQ(f.Logged("book: its settings are saved"), 1);
}

TEST(SettingsSession, RetriesTheFirstSaveFromTheLibraryAndForgetsItWhenTheCardChanges) {
  Fixture f;
  EXPECT_FALSE(f.session.Read());
  f.session.Device().ChooseLight(45);
  f.session.Device().LightSwitched(0);
  f.storage.failWrites = bn::core::StorageStatus::kFailed;
  Save(f.session, InForce());
  f.storage.failWrites = bn::core::StorageStatus::kOk;
  f.session.SavePending();
  EXPECT_EQ(f.OnCard(), WithLight(45, false));
  f.session.SavePending();
  EXPECT_EQ(f.Logged("book: its settings are saved"), 1);

  f.storage.failWrites = bn::core::StorageStatus::kFailed;
  Save(f.session, InForce(Justification::kJustified));
  f.storage.failWrites = bn::core::StorageStatus::kOk;
  f.session.ForgetCard();
  f.session.SavePending();
  EXPECT_EQ(f.OnCard(), WithLight(45, false));
}

TEST(SettingsSession, SavesEveryPixelAndForgetsItOnCardChange) {
  Fixture f;
  f.session.UseSizeDensity(217);
  ASSERT_FALSE(f.session.Read());
  for (std::uint16_t size = 22; size <= 38; ++size) {
    f.session.ChooseSize(size);
    f.session.SaveBook("/books/a.epub", {});
    const auto saved = f.OnCard();
    if (!saved) {
      FAIL() << "Missing size " << size;
    }
    EXPECT_EQ(saved->bodySize, (bn::reader::BodySize{size, 217}));
    f.session.ForgetCard();
    ASSERT_TRUE(f.session.Read());
    bn::layout::ReadingChoices active;
    f.session.ApplyText(active, 40);
    EXPECT_EQ(active.size, size);
  }
  f.session.ForgetCard();
  bn::test::FakeStorage empty;
  f.storage.entries.swap(empty.entries);
  EXPECT_FALSE(f.session.Read());
  f.session.SaveBook("/books/new.epub", {});
  const auto saved = f.OnCard();
  if (!saved) {
    FAIL() << "No settings on the new card";
  }
  EXPECT_FALSE(saved->bodySize.Valid());
}

TEST(SettingsSession, ConvertsTheOriginalDensityOnceAndBoundsExtremeRatios) {
  using bn::reader::BodySize;
  EXPECT_EQ((BodySize{31, 235}).AtDensity(300), 40);
  EXPECT_EQ((BodySize{31, 200}).AtDensity(300), 47);
  EXPECT_EQ((BodySize{1, 65535}).AtDensity(1), 1);
  EXPECT_EQ((BodySize{65535, 1}).AtDensity(65535), 65535);
  EXPECT_EQ((BodySize{31, 0}).AtDensity(235), 0);
  EXPECT_EQ((BodySize{31, 235}).AtDensity(0), 0);
}

TEST(SettingsSession, KeepsTemporaryTextOptionsAcrossCardsWithoutSavingThem) {
  Fixture f;
  auto saved = InForce(Justification::kAsTheBook);
  saved.margin = 90;
  f.session.UseSizeDensity(217);
  saved.bodySize = {40, 217};
  f.Leave(saved);
  f.session.UseGivenMargin();
  f.session.GiveJustification(Justification::kJustified);
  ASSERT_TRUE(f.session.Read());
  bn::layout::ReadingChoices active;
  active.pageMargin = 8;
  f.session.ApplyText(active, 40);
  EXPECT_EQ(active.pageMargin, 8);
  EXPECT_EQ(active.justification, Justification::kJustified);
  EXPECT_EQ(active.size, 40);
  f.session.Device().ChooseSleepScreen(SleepScreen::kBand);
  f.session.SaveBook(saved.Book(), active);
  saved.sleepScreen = SleepScreen::kBand;
  EXPECT_EQ(f.OnCard(), saved);

  f.session.ForgetCard();
  // The reader inserts another card.
  bn::test::FakeStorage second;
  f.storage.entries.swap(second.entries);
  saved.bodySize = {20, 217};
  saved.margin = 12;
  f.Leave(saved);
  ASSERT_TRUE(f.session.Read());
  f.session.ApplyText(active, 40);
  EXPECT_EQ(active.pageMargin, 8);
  EXPECT_EQ(active.justification, Justification::kJustified);
  EXPECT_EQ(active.size, 20);
  f.session.SaveBook(saved.Book(), active);
  EXPECT_EQ(f.OnCard(), saved);
}

TEST(SettingsSession, SavesAFamilyNameOnlyOnceTheReaderHasChosenATypeface) {
  Fixture f;
  EXPECT_FALSE(f.session.Read());
  bn::layout::ReadingChoices active;
  const auto save = [&](std::string_view family) { f.session.SaveBook("/books/a.epub", active, family); };
  const auto kept = [&] {
    const auto settings = f.OnCard();
    return settings ? std::string(settings->Family()) : "nothing on the card";
  };
  save("First");
  EXPECT_EQ(kept(), "");

  f.session.ChooseFamily();
  save("First");
  EXPECT_EQ(kept(), "First");

  // The fonts image of another device lacks the family, so it shows its own
  // sans.
  active.kind = bn::draw::FaceRole::kSans;
  active.justification = Justification::kJustified;
  save("Second");
  EXPECT_EQ(kept(), "First");
  const auto settings = f.OnCard();
  if (!settings) {
    FAIL() << "there are no settings on the card";
  }
  EXPECT_EQ(settings->kind, bn::draw::FaceRole::kSerif);
  EXPECT_EQ(settings->justification, Justification::kJustified);
}

TEST(SettingsSession, AShortcutCannotReplaceUnreadableSettings) {
  Fixture f;
  f.Leave(InForce());
  f.storage.failReads = true;
  EXPECT_FALSE(f.session.Read());
  f.storage.failReads = false;
  f.session.Device().LightSwitched(0);
  EXPECT_FALSE(f.session.Known());
  Save(f.session, InForce(Justification::kJustified));
  f.session.SavePending();
  EXPECT_EQ(f.OnCard(), InForce());
}

TEST(SettingsSession, TriesAgainAtTheNextSaveAfterOneThatFailed) {
  Fixture f;
  EXPECT_FALSE(f.session.Read());
  f.storage.failWrites = bn::core::StorageStatus::kFailed;
  Save(f.session, InForce());
  EXPECT_EQ(f.Logged("book: the viewer could not save its settings ("), 1);
  EXPECT_EQ(f.Logged("book: its settings are saved"), 0);
  f.storage.failWrites = bn::core::StorageStatus::kOk;
  Save(f.session, InForce());
  EXPECT_EQ(f.Logged("book: its settings are saved"), 1);
  EXPECT_EQ(f.OnCard(), InForce());
}

}  // namespace
