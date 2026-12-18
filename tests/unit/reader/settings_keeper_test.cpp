#include "reader/settings_keeper.h"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>

#include "core/slot_file.h"
#include "core/storage.h"
#include "core/trace_stream.h"
#include "draw/font.h"
#include "layout/reading_choices.h"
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
