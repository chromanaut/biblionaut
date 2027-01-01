#include "settings/settings_file.h"

#include <gtest/gtest.h>
#include <zlib.h>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <utility>

#include "books/library_place.h"
#include "core/light.h"
#include "core/slot_file.h"
#include "core/storage.h"
#include "draw/font.h"
#include "epub/place_file.h"
#include "layout/reading_choices.h"
#include "settings/reader_settings.h"
#include "storage_fakes.h"

namespace {

using bn::core::SlotStatus;
using bn::core::StorageStatus;
using bn::draw::FaceRole;
using bn::layout::Justification;
using bn::reader::LibraryPlace;
using bn::reader::ReaderSettings;
using bn::reader::SettingsFile;
using bn::reader::SleepScreen;
using bn::test::FakeStorage;
using Bytes = FakeStorage::Bytes;

const char* const kPath = "/settings";

std::uint32_t U16(const Bytes& bytes, std::size_t at) { return bytes.at(at) | (std::uint32_t{bytes.at(at + 1)} << 8U); }
std::uint32_t U32(const Bytes& bytes, std::size_t at) { return U16(bytes, at) | (U16(bytes, at + 2) << 16U); }
std::uint32_t Crc(const Bytes& bytes, std::size_t from, std::size_t to) {
  return static_cast<std::uint32_t>(crc32(0, bytes.data() + from, static_cast<uInt>(to - from)));
}
// Corrects a slot's checksum after a test has changed its bytes.
void Reseal(Bytes& bytes, std::size_t at) {
  const std::uint32_t checksum = Crc(bytes, at, at + 508);
  for (std::size_t i = 0; i < 4; ++i) {
    bytes[at + 508 + i] = static_cast<std::uint8_t>(checksum >> (8U * i));
  }
}

ReaderSettings Settings(std::uint16_t pixels, FaceRole kind, Justification justification, const std::string& book) {
  ReaderSettings settings;
  if (pixels != 0) {
    settings.bodySize = {pixels, 217};
  }
  settings.kind = kind;
  settings.justification = justification;
  EXPECT_TRUE(settings.SetBook(book));
  return settings;
}

struct SettingsFixture {
  SettingsFixture() { EXPECT_EQ(storage.Start(), StorageStatus::kOk); }
  const Bytes& OnCard() const { return storage.entries.at(kPath).durable; }

  FakeStorage storage;
  SettingsFile file{storage};
};

TEST(SettingsFile, SavesEachSettingAtItsPlaceInTheSlot) {
  SettingsFixture fixture;
  ReaderSettings settings = Settings(31, FaceRole::kSans, Justification::kJustified, "/books/Dune.epub");
  settings.sleepScreen = SleepScreen::kBand;
  settings.light = 40;
  settings.lightOn = false;
  settings.vibration = false;
  settings.warmth = 70;
  settings.margin = 300;
  settings.inLibrary = true;
  settings.SetPart("Loomings");
  settings.libraryPlace = {.read = 0x01020304, .row = 5};
  settings.libraryPlace.SetName("Emma.epub");
  ASSERT_EQ(fixture.file.Write(kPath, settings), SlotStatus::kOk);
  const Bytes& bytes = fixture.OnCard();
  ASSERT_EQ(bytes.size(), 512U);
  EXPECT_EQ(std::string(bytes.begin(), bytes.begin() + 4), "BNST");
  EXPECT_EQ(U16(bytes, 4), 2U);  // The version of the format.
  EXPECT_EQ(U16(bytes, 6), 0U);
  EXPECT_EQ(U32(bytes, 8), 1U);
  EXPECT_EQ(bytes[12], 0);
  EXPECT_EQ(U16(bytes, 326), 31U);
  EXPECT_EQ(U16(bytes, 328), 217U);
  EXPECT_EQ(bytes[13], 1);  // Sans.
  EXPECT_EQ(bytes[14], 2);  // Justified.
  EXPECT_EQ(bytes[15], 1);  // A band over the page.
  EXPECT_EQ(U16(bytes, 16), 16U);
  EXPECT_EQ(std::string(bytes.begin() + 18, bytes.begin() + 34), "/books/Dune.epub");
  EXPECT_EQ(bytes[273], 41);  // The light's position, plus one.
  EXPECT_EQ(bytes[274], 1);   // The vibration off.
  EXPECT_EQ(bytes[275], 71);  // The light's warmth, plus one.
  EXPECT_EQ(U16(bytes, 276), 301U);
  EXPECT_EQ(bytes[278], 1);  // The light is off.
  EXPECT_EQ(bytes[330], 1);  // The device slept in the library.
  EXPECT_EQ(bytes[331], 8);
  EXPECT_EQ(std::string(bytes.begin() + 332, bytes.begin() + 340), "Loomings");
  EXPECT_EQ(U32(bytes, 452), 0x01020304U);
  const std::string name = "Emma.epub";
  EXPECT_EQ(U32(bytes, 456), Crc(Bytes(name.begin(), name.end()), 0, name.size()));
  EXPECT_EQ(bytes[460], 5);
  EXPECT_EQ(bytes[461], 9);
  EXPECT_EQ(std::string(bytes.begin() + 462, bytes.begin() + 471), name);
  for (std::size_t i = 34; i < 508; ++i) {
    if ((i < 273 || i > 278) && (i < 326 || i > 339) && (i < 452 || i > 470)) {
      ASSERT_EQ(bytes[i], 0) << "byte " << i;
    }
  }
  EXPECT_EQ(U32(bytes, 508), Crc(bytes, 0, 508));
  EXPECT_EQ(fixture.file.Read(kPath), settings);
}

TEST(SettingsFile, IgnoresAnOldIndexOrIncompleteSizeWithoutLosingTheBook) {
  SettingsFixture fixture;
  const auto settings = Settings(0, FaceRole::kSerif, Justification::kAsTheBook, "/books/a.epub");
  ASSERT_EQ(fixture.file.Write(kPath, settings), SlotStatus::kOk);
  const Bytes bytes = fixture.OnCard();
  for (const auto at : {12U, 326U, 328U}) {
    auto changed = bytes;
    changed[at] = 3;
    Reseal(changed, 0);
    fixture.storage.Put(kPath, changed);
    EXPECT_EQ(fixture.file.Read(kPath), settings);
  }
}

TEST(SettingsFile, KeepsTheFamilyByNameAndIgnoresInvalidNames) {
  SettingsFixture fixture;
  auto settings = Settings(2, FaceRole::kSans, Justification::kJustified, "/books/a.epub");
  EXPECT_FALSE(settings.SetFamily(std::string(47, 'a')));
  ASSERT_TRUE(settings.SetFamily("Deuxième"));
  ASSERT_EQ(fixture.file.Write(kPath, settings), SlotStatus::kOk);
  EXPECT_EQ(fixture.file.Read(kPath), settings);
  Bytes bytes = fixture.OnCard();
  EXPECT_EQ(bytes[279], 9U);
  EXPECT_EQ(bytes[280], 'D');
  ASSERT_TRUE(settings.SetFamily(""));
  bytes[280] = 0xff;
  Reseal(bytes, 0);
  fixture.storage.Put(kPath, bytes);
  EXPECT_EQ(fixture.file.Read(kPath), settings);
  bytes[280] = 'D';
  bytes[279] = 47;
  Reseal(bytes, 0);
  fixture.storage.Put(kPath, bytes);
  EXPECT_EQ(fixture.file.Read(kPath), settings);
}

TEST(SettingsFile, ReadsBackEachTypefaceAlignmentAndAPathOfTheMostBytes) {
  SettingsFixture fixture;
  const std::string longest = "/books/" + std::string(ReaderSettings::kMostPathBytes - 12, 'n') + ".epub";
  ASSERT_EQ(longest.size(), ReaderSettings::kMostPathBytes);
  for (const FaceRole kind : {FaceRole::kSerif, FaceRole::kSans}) {
    for (const Justification justification :
         {Justification::kRagged, Justification::kAsTheBook, Justification::kJustified}) {
      for (const SleepScreen screen : {SleepScreen::kCover, SleepScreen::kBand, SleepScreen::kPlain}) {
        ReaderSettings settings = Settings(255, kind, justification, longest);
        settings.sleepScreen = screen;
        ASSERT_EQ(fixture.file.Write(kPath, settings), SlotStatus::kOk);
        EXPECT_EQ(fixture.file.Read(kPath), settings);
      }
    }
  }
  // No book.
  ReaderSettings none = Settings(0, FaceRole::kSerif, Justification::kRagged, "");
  ASSERT_EQ(fixture.file.Write(kPath, none), SlotStatus::kOk);
  const auto read = fixture.file.Read(kPath);
  if (!read) {
    FAIL() << "no settings read";
  }
  EXPECT_TRUE(read->Book().empty());
}

TEST(SettingsFile, KeepsTheLightsPositionFromNoneToItsMostAndReadsAnyOtherByteAsNone) {
  ReaderSettings settings = Settings(0, FaceRole::kSerif, Justification::kRagged, "/books/a.epub");
  for (const std::optional<std::uint8_t> light :
       {std::optional<std::uint8_t>(), std::optional<std::uint8_t>(0), std::optional<std::uint8_t>(1),
        std::optional<std::uint8_t>(bn::core::kLightMost)}) {
    // A new file, so that the settings are in the first slot.
    SettingsFixture fixture;
    settings.light = light;
    ASSERT_EQ(fixture.file.Write(kPath, settings), SlotStatus::kOk);
    EXPECT_EQ(fixture.file.Read(kPath), settings);
    EXPECT_EQ(fixture.OnCard()[273], light ? *light + 1 : 0);
  }
  // Write() limits the position to the highest.
  SettingsFixture fixture;
  settings.light = 250;
  ASSERT_EQ(fixture.file.Write(kPath, settings), SlotStatus::kOk);
  settings.light = bn::core::kLightMost;
  EXPECT_EQ(fixture.file.Read(kPath), settings);
  // An invalid byte on the card reads as no position.
  Bytes bytes = fixture.OnCard();
  bytes[273] = bn::core::kLightMost + 2;
  Reseal(bytes, 0);
  fixture.storage.Put(kPath, bytes);
  const auto read = fixture.file.Read(kPath);
  if (!read) {
    FAIL() << "no settings read";
  }
  EXPECT_EQ(read->light, std::nullopt);
}

TEST(SettingsFile, KeepsTheVibrationOnOffOrNoneAndReadsAnyOtherByteAsNone) {
  ReaderSettings settings = Settings(0, FaceRole::kSerif, Justification::kRagged, "/books/a.epub");
  for (const std::optional<bool> vibration :
       {std::optional<bool>(), std::optional<bool>(false), std::optional<bool>(true)}) {
    // A new file, so that the settings are in the first slot.
    SettingsFixture fixture;
    settings.vibration = vibration;
    ASSERT_EQ(fixture.file.Write(kPath, settings), SlotStatus::kOk);
    EXPECT_EQ(fixture.file.Read(kPath), settings);
    EXPECT_EQ(fixture.OnCard()[274], !vibration ? 0 : *vibration ? 2 : 1);
  }
  // An invalid byte reads as no value, like the zero that older firmware wrote.
  SettingsFixture fixture;
  ASSERT_EQ(fixture.file.Write(kPath, settings), SlotStatus::kOk);
  Bytes bytes = fixture.OnCard();
  bytes[274] = 3;
  Reseal(bytes, 0);
  fixture.storage.Put(kPath, bytes);
  const auto read = fixture.file.Read(kPath);
  if (!read) {
    FAIL() << "no settings read";
  }
  EXPECT_EQ(read->vibration, std::nullopt);
  settings.vibration.reset();
  EXPECT_EQ(read, settings);
}

TEST(SettingsFile, KeepsTheLightSwitchedOnOffOrNoneAndReadsAnyOtherByteAsNone) {
  ReaderSettings settings = Settings(0, FaceRole::kSerif, Justification::kRagged, "/books/a.epub");
  settings.light = 40;
  for (const std::optional<bool> lightOn :
       {std::optional<bool>(), std::optional<bool>(false), std::optional<bool>(true)}) {
    // A new file, so that the settings are in the first slot.
    SettingsFixture fixture;
    settings.lightOn = lightOn;
    ASSERT_EQ(fixture.file.Write(kPath, settings), SlotStatus::kOk);
    EXPECT_EQ(fixture.file.Read(kPath), settings);
    EXPECT_EQ(fixture.OnCard()[278], !lightOn ? 0 : *lightOn ? 2 : 1);
    EXPECT_EQ(fixture.OnCard()[273], 41);  // The position stays.
  }
  // An invalid byte reads as no value, like the zero that older firmware wrote.
  SettingsFixture fixture;
  ASSERT_EQ(fixture.file.Write(kPath, settings), SlotStatus::kOk);
  Bytes bytes = fixture.OnCard();
  bytes[278] = 3;
  Reseal(bytes, 0);
  fixture.storage.Put(kPath, bytes);
  const auto read = fixture.file.Read(kPath);
  if (!read) {
    FAIL() << "no settings read";
  }
  EXPECT_EQ(read->lightOn, std::nullopt);
  settings.lightOn.reset();
  EXPECT_EQ(read, settings);
}

TEST(SettingsFile, KeepsWhetherTheDeviceSleptInTheLibraryAndReadsAnyOtherByteAsNot) {
  ReaderSettings settings = Settings(0, FaceRole::kSerif, Justification::kRagged, "/books/a.epub");
  for (const bool inLibrary : {false, true}) {
    // A new file, so that the settings are in the first slot.
    SettingsFixture fixture;
    settings.inLibrary = inLibrary;
    ASSERT_EQ(fixture.file.Write(kPath, settings), SlotStatus::kOk);
    EXPECT_EQ(fixture.OnCard()[330], inLibrary ? 1 : 0);
    EXPECT_EQ(fixture.file.Read(kPath), settings);
  }
  SettingsFixture fixture;
  ASSERT_EQ(fixture.file.Write(kPath, settings), SlotStatus::kOk);
  Bytes bytes = fixture.OnCard();
  bytes[330] = 2;
  Reseal(bytes, 0);
  fixture.storage.Put(kPath, bytes);
  settings.inLibrary = false;
  EXPECT_EQ(fixture.file.Read(kPath), settings);
}

TEST(SettingsFile, KeepsTheTitleOfThePartAndReadsOneSaidToBeTooLongAsNone) {
  ReaderSettings settings = Settings(0, FaceRole::kSerif, Justification::kRagged, "/books/a.epub");
  settings.inLibrary = true;
  const std::string most(ReaderSettings::kMostPartBytes, 'n');
  // SetPart() cuts a longer title, but never within a character.
  const std::string within = most.substr(1) + "\xC3\xA9";
  for (const auto& [title, kept] :
       {std::pair<std::string, std::string>{"", ""}, {most, most}, {most + "n", most}, {within, most.substr(1)}}) {
    SettingsFixture fixture;
    settings.SetPart(title);
    EXPECT_EQ(settings.Part(), kept);
    ASSERT_EQ(fixture.file.Write(kPath, settings), SlotStatus::kOk);
    EXPECT_EQ(fixture.OnCard()[331], kept.size());
    EXPECT_EQ(fixture.file.Read(kPath), settings);
  }
  // A shorter title leaves nothing of an earlier, longer title in the file.
  SettingsFixture fixture;
  settings.SetPart(most);
  settings.SetPart("One");
  ASSERT_EQ(fixture.file.Write(kPath, settings), SlotStatus::kOk);
  Bytes bytes = fixture.OnCard();
  EXPECT_EQ(bytes[335], 0);
  bytes[331] = 121;
  Reseal(bytes, 0);
  fixture.storage.Put(kPath, bytes);
  settings.SetPart("");
  EXPECT_EQ(fixture.file.Read(kPath), settings);
}

TEST(SettingsFile, SavesTheLibrarysPageAndIgnoresOneWhoseNameIsTooLong) {
  ReaderSettings settings = Settings(0, FaceRole::kSerif, Justification::kRagged, "/books/a.epub");
  const std::string most(LibraryPlace::kMostNameBytes, 'n');
  for (const auto& [name, kept] :
       {std::pair<std::string, std::string>{"a.epub", "a.epub"}, {most, most}, {most + " 2.epub", most}}) {
    SettingsFixture fixture;
    settings.libraryPlace = {.read = UINT32_MAX, .row = UINT8_MAX};
    settings.libraryPlace.SetName(name);
    ASSERT_EQ(fixture.file.Write(kPath, settings), SlotStatus::kOk);
    const auto read = fixture.file.Read(kPath);
    ASSERT_EQ(read, settings);
    if (!read) {
      FAIL() << "no settings";
    }
    EXPECT_EQ(read->libraryPlace.Name(), kept);
    EXPECT_TRUE(read->libraryPlace.BeganWith(name));
    EXPECT_FALSE(read->libraryPlace.BeganWith(most + " 1.epub"));
  }
  SettingsFixture fixture;
  ASSERT_EQ(fixture.file.Write(kPath, settings), SlotStatus::kOk);
  Bytes bytes = fixture.OnCard();
  bytes[461] = LibraryPlace::kMostNameBytes + 1;
  Reseal(bytes, 0);
  fixture.storage.Put(kPath, bytes);
  settings.libraryPlace = {};
  EXPECT_EQ(fixture.file.Read(kPath), settings);
}

TEST(SettingsFile, DistinguishesZeroMarginFromOldOrInvalidSettings) {
  SettingsFixture fixture;
  ReaderSettings settings = Settings(1, FaceRole::kSans, Justification::kJustified, "/books/a.epub");
  ASSERT_EQ(fixture.file.Write(kPath, settings), SlotStatus::kOk);
  EXPECT_EQ(U16(fixture.OnCard(), 276), 0U);
  EXPECT_EQ(fixture.file.Read(kPath), settings);
  Bytes bytes = fixture.OnCard();
  bytes[277] = 255;
  Reseal(bytes, 0);
  fixture.storage.Put(kPath, bytes);
  EXPECT_EQ(fixture.file.Read(kPath), settings);
  settings.margin = 0;
  ASSERT_EQ(fixture.file.Write(kPath, settings), SlotStatus::kOk);
  EXPECT_EQ(fixture.file.Read(kPath), settings);
  EXPECT_EQ(U16(fixture.OnCard(), 512 + 276), 1U);
}

TEST(SettingsFile, KeepsTheLightsWarmthFromNoneToItsMostAndReadsAnyOtherByteAsNone) {
  ReaderSettings settings = Settings(0, FaceRole::kSerif, Justification::kRagged, "/books/a.epub");
  for (const std::optional<std::uint8_t> warmth :
       {std::optional<std::uint8_t>(), std::optional<std::uint8_t>(0), std::optional<std::uint8_t>(1),
        std::optional<std::uint8_t>(bn::core::kWarmthMost)}) {
    // A new file, so that the settings are in the first slot.
    SettingsFixture fixture;
    settings.warmth = warmth;
    ASSERT_EQ(fixture.file.Write(kPath, settings), SlotStatus::kOk);
    EXPECT_EQ(fixture.file.Read(kPath), settings);
    EXPECT_EQ(fixture.OnCard()[275], warmth ? *warmth + 1 : 0);
  }
  // Write() limits the warmth to the highest.
  SettingsFixture fixture;
  settings.warmth = 250;
  ASSERT_EQ(fixture.file.Write(kPath, settings), SlotStatus::kOk);
  settings.warmth = bn::core::kWarmthMost;
  EXPECT_EQ(fixture.file.Read(kPath), settings);
  // An invalid byte reads as no warmth, like the zero that older firmware
  // wrote.
  Bytes bytes = fixture.OnCard();
  bytes[275] = bn::core::kWarmthMost + 2;
  Reseal(bytes, 0);
  fixture.storage.Put(kPath, bytes);
  const auto read = fixture.file.Read(kPath);
  if (!read) {
    FAIL() << "no settings read";
  }
  EXPECT_EQ(read->warmth, std::nullopt);
  settings.warmth.reset();
  EXPECT_EQ(read, settings);
}

TEST(SettingsFile, KeepsNoBookWhosePathIsTooLong) {
  ReaderSettings settings;
  EXPECT_TRUE(settings.SetBook("/books/a.epub"));
  EXPECT_FALSE(settings.SetBook(std::string(ReaderSettings::kMostPathBytes + 1, 'p')));
  EXPECT_TRUE(settings.Book().empty());
}

TEST(SettingsFile, ReadsAnUnknownTypefaceAlignmentOrSleepScreenAsTheDefaultAndALongPathAsNoBook) {
  SettingsFixture fixture;
  ASSERT_EQ(fixture.file.Write(kPath, Settings(1, FaceRole::kSans, Justification::kJustified, "/books/a.epub")),
            SlotStatus::kOk);
  Bytes bytes = fixture.OnCard();
  bytes[13] = 7;
  bytes[14] = 9;
  bytes[15] = 5;
  bytes[16] = 0;  // A path of 256 bytes, which is too long.
  bytes[17] = 1;
  Reseal(bytes, 0);
  fixture.storage.Put(kPath, bytes);
  const auto read = fixture.file.Read(kPath);
  if (!read) {
    FAIL() << "no settings read";
  }
  EXPECT_EQ(read->bodySize, (bn::reader::BodySize{1, 217}));
  EXPECT_EQ(read->kind, FaceRole::kSerif);
  EXPECT_EQ(read->justification, Justification::kRagged);
  EXPECT_EQ(read->sleepScreen, SleepScreen::kCover);
  EXPECT_TRUE(read->Book().empty());
}

TEST(SettingsFile, ReadsTheOlderSettingsWhenTheNewerSlotIsDamagedAndNoneFromAPlaceFile) {
  SettingsFixture fixture;
  const ReaderSettings older = Settings(0, FaceRole::kSerif, Justification::kRagged, "/books/a.epub");
  const ReaderSettings newer = Settings(1, FaceRole::kSans, Justification::kAsTheBook, "/books/b.epub");
  ASSERT_EQ(fixture.file.Write(kPath, older), SlotStatus::kOk);
  ASSERT_EQ(fixture.file.Write(kPath, newer), SlotStatus::kOk);
  EXPECT_EQ(fixture.file.Read(kPath), newer);
  Bytes bytes = fixture.OnCard();
  bytes[512 + 20] ^= 0x01U;
  fixture.storage.Put(kPath, bytes);
  EXPECT_EQ(fixture.file.Read(kPath), older);

  // A file with other contents, and no file.
  bytes[0] = 'X';
  bytes[512] = 'X';
  fixture.storage.Put(kPath, bytes);
  EXPECT_EQ(fixture.file.Read(kPath), std::unexpected(SlotStatus::kNone));
  EXPECT_EQ(fixture.file.Read("/no-such-file"), std::unexpected(SlotStatus::kNone));

  // A place file, which has whole slots with another mark.
  bn::epub::PlaceFile places(fixture.storage);
  ASSERT_EQ(places.Write("/place", bn::epub::SavedPlace{.chapter = 3}), bn::epub::PlaceStatus::kOk);
  ASSERT_EQ(places.Write("/place", bn::epub::SavedPlace{.chapter = 4}), bn::epub::PlaceStatus::kOk);
  EXPECT_EQ(fixture.file.Read("/place"), std::unexpected(SlotStatus::kNone));
}

TEST(SettingsFile, ReportsAFailedRead) {
  SettingsFixture fixture;
  ASSERT_EQ(fixture.file.Write(kPath, Settings(0, FaceRole::kSerif, Justification::kRagged, "")), SlotStatus::kOk);
  fixture.storage.failReads = true;
  EXPECT_EQ(fixture.file.Read(kPath), std::unexpected(SlotStatus::kStoreFailed));
  EXPECT_EQ(fixture.file.StoreStatus(), StorageStatus::kFailed);
}

}  // namespace
