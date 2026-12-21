#include "reader/settings_keeper.h"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "core/light.h"
#include "core/slot_file.h"
#include "core/storage.h"
#include "core/trace_stream.h"
#include "draw/font.h"
#include "layout/reading_choices.h"
#include "light_fakes.h"
#include "reader/card_paths.h"
#include "reader/settings_file.h"
#include "storage_fakes.h"
#include "stream_fakes.h"
#include "trace_fakes.h"

namespace {

using bn::layout::Justification;
using bn::reader::kSettingsPath;
using bn::reader::ReaderSettings;
using bn::reader::SettingsFile;
using bn::reader::SettingsKeeper;
using bn::reader::SleepScreen;

// What a viewer has in force: the sans, at the third size, in a book.
ReaderSettings InForce(Justification justification = Justification::kRagged) {
  ReaderSettings settings;
  settings.sizeStep = 2;
  settings.kind = bn::draw::FaceRole::kSans;
  settings.justification = justification;
  EXPECT_TRUE(settings.SetBook("/books/a.epub"));
  return settings;
}

struct Fixture {
  Fixture() { EXPECT_EQ(storage.Start(), bn::core::StorageStatus::kOk); }

  // The settings on the card, read without the keeper.
  std::optional<ReaderSettings> OnCard() {
    SettingsFile file(storage);
    const std::expected<ReaderSettings, bn::core::SlotStatus> read = file.Read(kSettingsPath);
    return read ? std::optional(*read) : std::nullopt;
  }
  // Puts settings on the card, as an earlier run would have left them.
  void Leave(const ReaderSettings& settings) {
    ASSERT_EQ(bn::core::MakeDirectories(storage, bn::reader::kReaderFolder), bn::core::StorageStatus::kOk);
    SettingsFile file(storage);
    ASSERT_EQ(file.Write(kSettingsPath, settings), bn::core::SlotStatus::kOk);
  }
  // How many of the lines logged so far begin with `text`.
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
  SettingsKeeper keeper{storage, trace.clock, stream};
};

TEST(SettingsKeeper, SavesWhatIsInForceWithTheSleepScreenLightWarmthAndVibrationThatTheReaderChose) {
  Fixture f;
  EXPECT_FALSE(f.keeper.Read().has_value());
  EXPECT_TRUE(f.keeper.Known());  // The card has none, so a save replaces nothing.
  f.keeper.ChooseSleepScreen(SleepScreen::kBand);
  f.keeper.ChooseLight(40);
  f.keeper.ChooseWarmth(70);
  f.keeper.ChooseVibration(false);
  f.keeper.Save(InForce());
  ReaderSettings want = InForce();
  want.sleepScreen = SleepScreen::kBand;
  want.light = 40;
  want.warmth = 70;
  want.vibration = false;
  EXPECT_EQ(f.OnCard(), want);

  SettingsKeeper next(f.storage, f.trace.clock, f.stream);
  EXPECT_EQ(next.Read(), want);
  EXPECT_EQ(next.SleepScreenChosen(), SleepScreen::kBand);
}

TEST(SettingsKeeper, SavesOnlyWhatDiffersFromWhatTheCardHas) {
  Fixture f;
  f.Leave(InForce());
  ASSERT_TRUE(f.keeper.Read().has_value());
  f.keeper.Save(InForce());
  EXPECT_EQ(f.Logged("book: its settings are saved"), 0);
  f.keeper.Save(InForce(Justification::kJustified));
  EXPECT_EQ(f.Logged("book: its settings are saved"), 1);
  f.keeper.Save(InForce(Justification::kJustified));
  EXPECT_EQ(f.Logged("book: its settings are saved"), 1);
}

TEST(SettingsKeeper, SavesNothingOverSettingsItCouldNotReadUntilTheReaderChooses) {
  Fixture f;
  f.Leave(InForce());
  f.storage.failReads = true;
  EXPECT_FALSE(f.keeper.Read().has_value());
  EXPECT_FALSE(f.keeper.Known());
  EXPECT_EQ(f.Logged("book: the viewer could not read its settings ("), 1);
  f.storage.failReads = false;
  f.keeper.Save(InForce(Justification::kJustified));
  EXPECT_EQ(f.OnCard(), InForce());
  f.keeper.Chosen();
  f.keeper.Save(InForce(Justification::kJustified));
  EXPECT_EQ(f.OnCard(), InForce(Justification::kJustified));
}

TEST(SettingsKeeper, SavesWhateverTheReaderChoosesOverSettingsItCouldNotRead) {
  struct Choice {
    const char* what = nullptr;
    void (*choose)(SettingsKeeper& keeper) = nullptr;
    // What the settings then keep.
    SleepScreen sleepScreen = SleepScreen::kCover;
    std::optional<std::uint8_t> light = std::nullopt;
    std::optional<bool> vibration = std::nullopt;
    std::optional<std::uint8_t> warmth = std::nullopt;
  };
  const std::array<Choice, 6> choices{{
      {.what = "a size, a typeface or a book", .choose = [](SettingsKeeper& keeper) { keeper.Chosen(); }},
      {.what = "an alignment", .choose = [](SettingsKeeper& keeper) { keeper.ChooseJustification(); }},
      {.what = "a sleep screen",
       .choose = [](SettingsKeeper& keeper) { keeper.ChooseSleepScreen(SleepScreen::kPlain); },
       .sleepScreen = SleepScreen::kPlain},
      {.what = "the light", .choose = [](SettingsKeeper& keeper) { keeper.ChooseLight(40); }, .light = 40},
      {.what = "the vibration",
       .choose = [](SettingsKeeper& keeper) { keeper.ChooseVibration(true); },
       .vibration = true},
      {.what = "the light's warmth", .choose = [](SettingsKeeper& keeper) { keeper.ChooseWarmth(70); }, .warmth = 70},
  }};
  for (const Choice& choice : choices) {
    SCOPED_TRACE(choice.what);
    Fixture f;
    f.Leave(InForce());
    f.storage.failReads = true;
    EXPECT_FALSE(f.keeper.Read().has_value());
    EXPECT_FALSE(f.keeper.Known());
    f.storage.failReads = false;
    choice.choose(f.keeper);
    f.keeper.Save(InForce(Justification::kJustified));
    ReaderSettings want = InForce(Justification::kJustified);
    want.sleepScreen = choice.sleepScreen;
    want.light = choice.light;
    want.vibration = choice.vibration;
    want.warmth = choice.warmth;
    EXPECT_EQ(f.OnCard(), want);
  }
}

TEST(SettingsKeeper, KeepsItsOwnAlignmentWhereOneWasGivenForTheRunUntilTheReaderChoosesOne) {
  Fixture f;
  f.Leave(InForce(Justification::kAsTheBook));
  f.keeper.GiveJustification();
  ASSERT_TRUE(f.keeper.Read().has_value());
  ReaderSettings now = InForce(Justification::kJustified);
  now.sizeStep = 4;
  f.keeper.Save(now);
  ReaderSettings want = InForce(Justification::kAsTheBook);
  want.sizeStep = 4;
  EXPECT_EQ(f.OnCard(), want);
  f.keeper.ChooseJustification();
  f.keeper.Save(now);
  EXPECT_EQ(f.OnCard(), now);
}

TEST(SettingsKeeper, KeepsLeftForAnAlignmentGivenForTheRunWhereTheCardHasNoSettings) {
  Fixture f;
  f.keeper.GiveJustification();
  EXPECT_FALSE(f.keeper.Read().has_value());
  f.keeper.Save(InForce(Justification::kJustified));
  EXPECT_EQ(f.OnCard(), InForce(Justification::kRagged));
}

// ---- The front light ----

// Settings with the light at `position`, its warmth and its switch.
ReaderSettings WithLight(std::optional<std::uint8_t> position, std::optional<bool> on = std::nullopt,
                         std::optional<std::uint8_t> warmth = std::nullopt) {
  ReaderSettings settings = InForce();
  settings.light = position;
  settings.lightOn = on;
  settings.warmth = warmth;
  return settings;
}

TEST(SettingsKeeper, SetsTheLightToTheWarmthAndThePositionKeptAsItReadsTheSettings) {
  Fixture f;
  f.Leave(WithLight(50, std::nullopt, 30));
  bn::test::FakeLight light;
  light.warm = true;
  f.keeper.UseLight(&light);
  ASSERT_TRUE(f.keeper.Read().has_value());
  EXPECT_EQ(light.warmths, std::vector<std::uint8_t>{30});
  EXPECT_EQ(light.sets, std::vector<std::uint16_t>{bn::core::LightAt(50)});
  // A switch kept on does the same.
  Fixture on;
  on.Leave(WithLight(50, true));
  bn::test::FakeLight lit;
  on.keeper.UseLight(&lit);
  ASSERT_TRUE(on.keeper.Read().has_value());
  EXPECT_EQ(lit.sets, std::vector<std::uint16_t>{bn::core::LightAt(50)});
  // A light of one color gets no warmth, and settings that keep no light
  // leave the light as the device started it.
  Fixture none;
  none.Leave(WithLight(std::nullopt, std::nullopt, 30));
  bn::test::FakeLight plain;
  plain.level = 300;
  none.keeper.UseLight(&plain);
  ASSERT_TRUE(none.keeper.Read().has_value());
  EXPECT_TRUE(plain.warmths.empty());
  EXPECT_TRUE(plain.sets.empty());
}

TEST(SettingsKeeper, LeavesTheLightOffWhereItWasSwitchedOffAndHasItComeOnAtThePositionKept) {
  Fixture f;
  f.Leave(WithLight(45, false));
  bn::test::FakeLight light;
  f.keeper.UseLight(&light);
  ASSERT_TRUE(f.keeper.Read().has_value());
  EXPECT_EQ(f.Logged("book: its settings are read: size 3 of the image's, the sans, ragged; asleep, the cover; "
                     "the light at 45, switched off"),
            1);
  EXPECT_TRUE(light.sets.empty());
  EXPECT_EQ(light.level, 0);
  EXPECT_EQ(light.Toggle(), bn::core::LightAt(45));

  // A device that starts its light by itself has it turned off.
  Fixture started;
  started.Leave(WithLight(45, false));
  bn::test::FakeLight lit;
  lit.level = 300;
  started.keeper.UseLight(&lit);
  ASSERT_TRUE(started.keeper.Read().has_value());
  EXPECT_EQ(lit.level, 0);
  EXPECT_EQ(lit.Toggle(), bn::core::LightAt(45));

  // With no position kept, the light comes on as a light first does.
  Fixture bare;
  bare.Leave(WithLight(std::nullopt, false));
  bn::test::FakeLight unset;
  bare.keeper.UseLight(&unset);
  ASSERT_TRUE(bare.keeper.Read().has_value());
  EXPECT_EQ(bare.Logged("book: its settings are read: size 3 of the image's, the sans, ragged; asleep, the cover; "
                        "the light switched off"),
            1);
  EXPECT_EQ(unset.Toggle(), bn::core::kFirstLightLevel);
}

TEST(SettingsKeeper, KeepsTheSwitchThatTheKeyOrMenuReports) {
  Fixture f;
  f.Leave(WithLight(45));
  bn::test::FakeLight light;
  f.keeper.UseLight(&light);
  ASSERT_TRUE(f.keeper.Read().has_value());
  // Nothing switched: nothing to save.
  f.keeper.Save(InForce());
  EXPECT_EQ(f.OnCard(), WithLight(45));
  // The key or the menu turns the light off, and the next save keeps that
  // with the position.
  f.keeper.LightSwitched(light.Toggle());
  f.keeper.Save(InForce());
  EXPECT_EQ(f.OnCard(), WithLight(45, false));
  f.keeper.Save(InForce());
  EXPECT_EQ(f.Logged("book: its settings are saved"), 1);
  // And on again.
  f.keeper.LightSwitched(light.Toggle());
  f.keeper.Save(InForce());
  EXPECT_EQ(f.OnCard(), WithLight(45, true));
}

TEST(SettingsKeeper, KeepsTheLevelThatALightCameOnAtWhereThePositionKeptDoesNotGiveIt) {
  // A reader who has never used the slider turns the light on with the key.
  Fixture f;
  bn::test::FakeLight light;
  f.keeper.UseLight(&light);
  EXPECT_FALSE(f.keeper.Read().has_value());
  f.keeper.Save(InForce());
  EXPECT_EQ(f.OnCard(), InForce());
  f.keeper.LightSwitched(light.Toggle());
  EXPECT_EQ(light.Level(), bn::core::kFirstLightLevel);
  f.keeper.Save(InForce());
  const std::uint8_t position = bn::core::LightPosition(bn::core::kFirstLightLevel);
  EXPECT_EQ(f.OnCard(), WithLight(position, true));

  // The next start turns the light on there, and off with the key keeps it
  // off at the start after.
  SettingsKeeper next(f.storage, f.trace.clock, f.stream);
  bn::test::FakeLight second;
  next.UseLight(&second);
  ASSERT_TRUE(next.Read().has_value());
  EXPECT_EQ(second.sets, std::vector<std::uint16_t>{bn::core::LightAt(position)});
  next.LightSwitched(second.Toggle());
  next.Save(InForce());
  SettingsKeeper last(f.storage, f.trace.clock, f.stream);
  bn::test::FakeLight third;
  last.UseLight(&third);
  ASSERT_TRUE(last.Read().has_value());
  EXPECT_TRUE(third.sets.empty());
}

TEST(SettingsKeeper, ASliderMovesAKeptSwitchAndKeepsNoneWhereTheSettingsKeepNone) {
  Fixture f;
  bn::test::FakeLight light;
  f.keeper.UseLight(&light);
  EXPECT_FALSE(f.keeper.Read().has_value());
  // The menu sets the light and then tells the keeper the position.
  light.Set(bn::core::LightAt(40));
  f.keeper.ChooseLight(40);
  f.keeper.Save(InForce());
  EXPECT_EQ(f.OnCard(), WithLight(40));
  light.Set(0);
  f.keeper.ChooseLight(0);
  f.keeper.Save(InForce());
  EXPECT_EQ(f.OnCard(), WithLight(0));
  // Once the settings keep a switch, a slider at 0 is off and above 0 is on.
  f.keeper.LightSwitched(light.Toggle());
  f.keeper.Save(InForce());
  EXPECT_EQ(f.OnCard(), WithLight(40, true));
  light.Set(0);
  f.keeper.ChooseLight(0);
  f.keeper.Save(InForce());
  EXPECT_EQ(f.OnCard(), WithLight(0, false));
  light.Set(bn::core::LightAt(25));
  f.keeper.ChooseLight(25);
  f.keeper.Save(InForce());
  EXPECT_EQ(f.OnCard(), WithLight(25, true));
}

TEST(SettingsKeeper, SavesASwitchOfTheLightOverWhatTheCardHasWhenAskedTo) {
  Fixture f;
  f.Leave(WithLight(45));
  bn::test::FakeLight light;
  f.keeper.UseLight(&light);
  ASSERT_TRUE(f.keeper.Read().has_value());
  f.keeper.SavePending();
  EXPECT_EQ(f.Logged("book: its settings are saved"), 0);
  f.keeper.LightSwitched(light.Toggle());
  f.keeper.SavePending();
  EXPECT_EQ(f.Logged("book: its settings are saved"), 1);
  EXPECT_EQ(f.OnCard(), WithLight(45, false));

  // Without a light it does nothing, and with no settings on the card it
  // keeps the switch for the next save.
  Fixture dark;
  dark.Leave(InForce());
  ASSERT_TRUE(dark.keeper.Read().has_value());
  dark.keeper.SavePending();
  EXPECT_EQ(dark.Logged("book: its settings are saved"), 0);
  Fixture fresh;
  bn::test::FakeLight unset;
  fresh.keeper.UseLight(&unset);
  EXPECT_FALSE(fresh.keeper.Read().has_value());
  fresh.keeper.LightSwitched(unset.Toggle());
  fresh.keeper.SavePending();
  EXPECT_FALSE(fresh.OnCard().has_value());
  fresh.keeper.Save(InForce());
  EXPECT_EQ(fresh.OnCard(), WithLight(bn::core::LightPosition(bn::core::kFirstLightLevel), true));
}

TEST(SettingsKeeper, RetriesTheFirstSaveFromTheLibraryAndForgetsItWhenTheCardChanges) {
  Fixture f;
  EXPECT_FALSE(f.keeper.Read().has_value());
  f.keeper.ChooseLight(45);
  f.keeper.LightSwitched(0);
  f.storage.failWrites = bn::core::StorageStatus::kFailed;
  f.keeper.Save(InForce());
  f.storage.failWrites = bn::core::StorageStatus::kOk;
  f.keeper.SavePending();
  EXPECT_EQ(f.OnCard(), WithLight(45, false));
  f.keeper.SavePending();
  EXPECT_EQ(f.Logged("book: its settings are saved"), 1);

  f.storage.failWrites = bn::core::StorageStatus::kFailed;
  f.keeper.Save(InForce(Justification::kJustified));
  f.storage.failWrites = bn::core::StorageStatus::kOk;
  f.keeper.ForgetCard();
  f.keeper.SavePending();
  EXPECT_EQ(f.OnCard(), WithLight(45, false));
}

TEST(SettingsKeeper, TriesAgainAtTheNextSaveAfterOneThatFailed) {
  Fixture f;
  EXPECT_FALSE(f.keeper.Read().has_value());
  f.storage.failWrites = bn::core::StorageStatus::kFailed;
  f.keeper.Save(InForce());
  EXPECT_EQ(f.Logged("book: the viewer could not save its settings ("), 1);
  EXPECT_EQ(f.Logged("book: its settings are saved"), 0);
  f.storage.failWrites = bn::core::StorageStatus::kOk;
  f.keeper.Save(InForce());
  EXPECT_EQ(f.Logged("book: its settings are saved"), 1);
  EXPECT_EQ(f.OnCard(), InForce());
}

}  // namespace
