#include "draw/glyph_store.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <random>
#include <span>
#include <tuple>
#include <vector>

#include "core/checksum.h"
#include "core/endian.h"
#include "core/nor_flash.h"
#include "draw/font.h"

namespace {

using bn::core::MemoryNorFlash;
using bn::draw::GlyphKey;
using bn::draw::GlyphStore;
using bn::draw::GlyphStoreGroup;
using bn::draw::GlyphStoreShape;
using bn::draw::GlyphStoreStatus;
using bn::draw::StoredGlyph;

constexpr std::size_t kSector = MemoryNorFlash::kSectorBytes;
// A group of one sector with a few slots, which a test fills quickly.
constexpr GlyphStoreShape kSmall{.groupSectors = 1, .slots = 24};

using Model =
    std::map<std::tuple<std::uint32_t, std::uint32_t, std::uint16_t, std::uint16_t>, std::vector<std::uint8_t>>;

auto Tuple(const GlyphKey& key) { return std::make_tuple(key.font, key.glyph, key.size, key.rules); }

std::size_t Draw(std::mt19937& random, std::size_t below) { return std::size_t{random()} % below; }

// The bytes that the tests store for a key: any length, and different for
// every key.
std::vector<std::uint8_t> ValueOf(const GlyphKey& key, std::size_t length) {
  std::vector<std::uint8_t> value(length);
  std::uint32_t state = key.font * 2654435761U + key.glyph * 40503U + key.size * 7U + key.rules;
  for (std::uint8_t& byte : value) {
    state = state * 1664525U + 1013904223U;
    byte = static_cast<std::uint8_t>(state >> 24U);
  }
  return value;
}

bool Same(std::span<const std::uint8_t> found, const std::vector<std::uint8_t>& value) {
  return std::ranges::equal(found, value);
}

// Every value of the model is in the store, byte for byte.
void ExpectHolds(GlyphStore& store, const Model& model) {
  for (const auto& [key, value] : model) {
    const GlyphKey glyph{
        .font = std::get<0>(key), .glyph = std::get<1>(key), .size = std::get<2>(key), .rules = std::get<3>(key)};
    ASSERT_TRUE(Same(store.Find(glyph), value)) << "glyph " << glyph.glyph << " of font " << glyph.font;
  }
}

// A key that `group` takes first.
GlyphKey KeyIn(const GlyphStore& store, std::size_t group, std::uint32_t& next) {
  for (;;) {
    const GlyphKey key{.font = 7, .glyph = next++, .size = 30, .rules = 1};
    if (store.GroupOf(key) == group) {
      return key;
    }
  }
}

TEST(GlyphStore, FindsWhatWasPut) {
  std::vector<std::uint8_t> memory(64 * kSector, 0xFF);
  MemoryNorFlash flash(memory);
  GlyphStore store;
  ASSERT_EQ(store.Open(flash), GlyphStoreStatus::kOk);
  EXPECT_EQ(store.Groups(), 8U);
  EXPECT_EQ(store.GroupBytes(), 8 * kSector);
  // NOLINTNEXTLINE(bugprone-random-generator-seed): the same keys every run, so that a failure can be found again.
  std::mt19937 random(1);
  Model model;
  for (std::uint32_t i = 0; i < 1200; ++i) {
    const std::size_t font = Draw(random, 4);
    const std::size_t glyph = Draw(random, 2000);
    const GlyphKey key{
        .font = static_cast<std::uint32_t>(font), .glyph = static_cast<std::uint32_t>(glyph), .size = 30, .rules = 1};
    const std::size_t length = 8 + Draw(random, 200);
    const std::vector<std::uint8_t> value = ValueOf(key, length);
    const bool known = model.contains(Tuple(key));
    const GlyphStoreStatus status = store.Put(key, value);
    ASSERT_EQ(status, known ? GlyphStoreStatus::kPresent : GlyphStoreStatus::kOk) << i;
    model.try_emplace(Tuple(key), value);
  }
  ExpectHolds(store, model);
  // A key that differs in any part has no value.
  EXPECT_TRUE(store.Find({.font = 9, .glyph = 1, .size = 30, .rules = 1}).empty());
  const GlyphKey stored{
      .font = std::get<0>(model.begin()->first), .glyph = std::get<1>(model.begin()->first), .size = 30, .rules = 1};
  ASSERT_FALSE(store.Find(stored).empty());
  EXPECT_TRUE(store.Find({.font = stored.font, .glyph = stored.glyph, .size = 31, .rules = 1}).empty());
  EXPECT_TRUE(store.Find({.font = stored.font, .glyph = stored.glyph, .size = 30, .rules = 2}).empty());
  // The flash never had to set a bit again, and nothing was erased.
  EXPECT_EQ(flash.Refused(), 0U);
  EXPECT_EQ(flash.Erases(), 0U);

  // Another store over the same flash finds everything, having read nothing
  // when it opened.
  GlyphStore again;
  ASSERT_EQ(again.Open(flash), GlyphStoreStatus::kOk);
  ExpectHolds(again, model);
}

TEST(GlyphStore, KeepsTheFirstValueOfAKey) {
  std::vector<std::uint8_t> memory(4 * kSector, 0xFF);
  MemoryNorFlash flash(memory);
  GlyphStore store;
  ASSERT_EQ(store.Open(flash, kSmall), GlyphStoreStatus::kOk);
  const GlyphKey key{.font = 1, .glyph = 2, .size = 3, .rules = 4};
  const std::vector<std::uint8_t> first = ValueOf(key, 40);
  ASSERT_EQ(store.Put(key, first), GlyphStoreStatus::kOk);
  const std::size_t writes = flash.Writes();
  const std::vector<std::uint8_t> second(40, 0x11);
  EXPECT_EQ(store.Put(key, second), GlyphStoreStatus::kPresent);
  EXPECT_EQ(flash.Writes(), writes);
  EXPECT_TRUE(Same(store.Find(key), first));
  EXPECT_EQ(store.LastGroup(), store.GroupOf(key));
}

TEST(GlyphStore, StoresAValueGivenInTwoParts) {
  std::vector<std::uint8_t> memory(4 * kSector, 0xFF);
  MemoryNorFlash flash(memory);
  GlyphStore store;
  ASSERT_EQ(store.Open(flash, kSmall), GlyphStoreStatus::kOk);
  const GlyphKey key{.font = 1, .glyph = 2, .size = 3, .rules = 4};
  const std::vector<std::uint8_t> value = ValueOf(key, 700);
  ASSERT_EQ(store.Put(key, std::span(value).first(8), std::span(value).subspan(8)), GlyphStoreStatus::kOk);
  EXPECT_TRUE(Same(store.Find(key), value));
}

TEST(GlyphStore, WritesAShortValueWithTwoWrites) {
  std::vector<std::uint8_t> memory(8 * kSector, 0xFF);
  MemoryNorFlash flash(memory);
  GlyphStore store;
  ASSERT_EQ(store.Open(flash, {.groupSectors = 8, .slots = 508}), GlyphStoreStatus::kOk);
  const GlyphKey first{.font = 1, .glyph = 1, .size = 30, .rules = 1};
  // The first value of a group also writes the group's header.
  ASSERT_EQ(store.Put(first, ValueOf(first, 120)), GlyphStoreStatus::kOk);
  EXPECT_EQ(flash.Writes(), 3U);
  const GlyphKey second{.font = 1, .glyph = 2, .size = 30, .rules = 1};
  ASSERT_EQ(store.Put(second, ValueOf(second, 120)), GlyphStoreStatus::kOk);
  EXPECT_EQ(flash.Writes(), 5U);
  // A long value takes a write for each kWriteBytes of its record.
  const GlyphKey third{.font = 1, .glyph = 3, .size = 30, .rules = 1};
  ASSERT_EQ(store.Put(third, ValueOf(third, 1000)), GlyphStoreStatus::kOk);
  EXPECT_EQ(flash.Writes(), 5U + (19 + 1000 + GlyphStore::kWriteBytes - 1) / GlyphStore::kWriteBytes + 1);
  EXPECT_EQ(flash.BytesWritten(), 16U + (19U + 120 + 8) * 2 + 19U + 1000 + 8);
}

TEST(GlyphStore, ExaminesFewSlots) {
  std::vector<std::uint8_t> memory(128 * kSector, 0xFF);
  MemoryNorFlash flash(memory);
  GlyphStore store;
  ASSERT_EQ(store.Open(flash), GlyphStoreStatus::kOk);
  // About as many values as fill half of the store.
  std::vector<GlyphKey> keys;
  for (std::uint32_t glyph = 0; glyph < 2000; ++glyph) {
    const GlyphKey key{.font = 0xABCD1234U, .glyph = glyph, .size = 34, .rules = 1};
    ASSERT_EQ(store.Put(key, ValueOf(key, 110)), GlyphStoreStatus::kOk) << glyph;
    keys.push_back(key);
  }
  std::uint64_t steps = 0;
  for (const GlyphKey& key : keys) {
    ASSERT_FALSE(store.Find(key).empty());
    ASSERT_LE(store.LastSteps(), GlyphStore::kMostProbes);
    steps += store.LastSteps();
  }
  // A value in its own group, in a table that is a quarter full.
  EXPECT_LT(steps, keys.size() * 3 / 2);
  // A key that the store lacks costs a search of both of its groups.
  for (std::uint32_t glyph = 5000; glyph < 5200; ++glyph) {
    EXPECT_TRUE(store.Find({.font = 0xABCD1234U, .glyph = glyph, .size = 34, .rules = 1}).empty());
    EXPECT_LE(store.LastSteps(), 2 * GlyphStore::kMostProbes);
  }
}

TEST(GlyphStore, SpreadsAFontsGlyphsOverItsGroups) {
  std::vector<std::uint8_t> memory(64 * kSector, 0xFF);
  MemoryNorFlash flash(memory);
  GlyphStore store;
  ASSERT_EQ(store.Open(flash, kSmall), GlyphStoreStatus::kOk);
  ASSERT_EQ(store.Groups(), 64U);
  std::vector<std::size_t> count(64);
  for (std::uint32_t glyph = 0; glyph < 6400; ++glyph) {
    ++count[store.GroupOf({.font = 0x5EED5EEDU, .glyph = glyph, .size = 30, .rules = 1})];
  }
  // A hundred to a group on average.
  EXPECT_GT(*std::ranges::min_element(count), 60U);
  EXPECT_LT(*std::ranges::max_element(count), 140U);
}

TEST(GlyphStore, PutsAsideWhatItsGroupHasNoRoomFor) {
  std::vector<std::uint8_t> memory(4 * kSector, 0xFF);
  MemoryNorFlash flash(memory);
  GlyphStore store;
  ASSERT_EQ(store.Open(flash, kSmall), GlyphStoreStatus::kOk);
  std::uint32_t next = 0;
  Model own;
  Model aside;
  // Values of 300 bytes: a group of one sector holds twelve of them.
  GlyphStoreStatus status = GlyphStoreStatus::kOk;
  for (int i = 0; i < 100 && status != GlyphStoreStatus::kFull; ++i) {
    const GlyphKey key = KeyIn(store, 1, next);
    const std::vector<std::uint8_t> value = ValueOf(key, 300);
    status = store.Put(key, value);
    if (status == GlyphStoreStatus::kOk) {
      EXPECT_TRUE(aside.empty()) << "a value went to the key's own group after one went aside";
      EXPECT_EQ(store.LastGroup(), 1U);
      own.try_emplace(Tuple(key), value);
    } else if (status == GlyphStoreStatus::kAside) {
      EXPECT_EQ(store.LastGroup(), 2U);
      aside.try_emplace(Tuple(key), value);
    } else {
      ASSERT_EQ(status, GlyphStoreStatus::kFull);
    }
  }
  ASSERT_EQ(own.size(), 12U);
  ASSERT_EQ(aside.size(), 12U);
  EXPECT_EQ(status, GlyphStoreStatus::kFull);
  ExpectHolds(store, own);
  ExpectHolds(store, aside);
  EXPECT_EQ(store.Describe(1).values, 12U);
  EXPECT_EQ(store.Describe(2).values, 12U);
  EXPECT_LT(store.Describe(1).bytesFree, 320U);

  // Erasing the key's own group makes room, and loses only what was in it.
  ASSERT_EQ(store.EraseStep(1), GlyphStoreStatus::kOk);
  EXPECT_EQ(store.Describe(1).state, GlyphStoreGroup::State::kErased);
  for (const auto& [key, value] : own) {
    EXPECT_TRUE(store.Find({.font = 7, .glyph = std::get<1>(key), .size = 30, .rules = 1}).empty());
  }
  ExpectHolds(store, aside);
  const GlyphKey key = KeyIn(store, 1, next);
  ASSERT_EQ(store.Put(key, ValueOf(key, 300)), GlyphStoreStatus::kOk);
  EXPECT_TRUE(Same(store.Find(key), ValueOf(key, 300)));
  // A value that is aside stays the key's value.
  const GlyphKey kept{.font = 7, .glyph = std::get<1>(aside.begin()->first), .size = 30, .rules = 1};
  EXPECT_EQ(store.Put(kept, ValueOf(kept, 300)), GlyphStoreStatus::kPresent);
  EXPECT_EQ(store.LastGroup(), 2U);
  EXPECT_EQ(flash.Refused(), 0U);
}

TEST(GlyphStore, TheLastGroupPutsAsideIntoTheFirst) {
  std::vector<std::uint8_t> memory(3 * kSector, 0xFF);
  MemoryNorFlash flash(memory);
  GlyphStore store;
  ASSERT_EQ(store.Open(flash, kSmall), GlyphStoreStatus::kOk);
  std::uint32_t next = 0;
  for (int i = 0; i < 12; ++i) {
    const GlyphKey key = KeyIn(store, 2, next);
    ASSERT_EQ(store.Put(key, ValueOf(key, 300)), GlyphStoreStatus::kOk);
  }
  const GlyphKey key = KeyIn(store, 2, next);
  ASSERT_EQ(store.Put(key, ValueOf(key, 300)), GlyphStoreStatus::kAside);
  EXPECT_EQ(store.LastGroup(), 0U);
  EXPECT_TRUE(Same(store.Find(key), ValueOf(key, 300)));
}

TEST(GlyphStore, AStoreOfOneGroupHasNowhereToPutAside) {
  std::vector<std::uint8_t> memory(kSector, 0xFF);
  MemoryNorFlash flash(memory);
  GlyphStore store;
  ASSERT_EQ(store.Open(flash, kSmall), GlyphStoreStatus::kOk);
  ASSERT_EQ(store.Groups(), 1U);
  Model model;
  for (std::uint32_t glyph = 0; glyph < 12; ++glyph) {
    const GlyphKey key{.font = 1, .glyph = glyph, .size = 30, .rules = 1};
    ASSERT_EQ(store.Put(key, ValueOf(key, 300)), GlyphStoreStatus::kOk);
    model.try_emplace(Tuple(key), ValueOf(key, 300));
  }
  const GlyphKey key{.font = 1, .glyph = 99, .size = 30, .rules = 1};
  EXPECT_EQ(store.Put(key, ValueOf(key, 300)), GlyphStoreStatus::kFull);
  EXPECT_TRUE(store.Find(key).empty());
  ExpectHolds(store, model);
}

TEST(GlyphStore, AGroupWithNoSlotLeftForAKeyPutsItAside) {
  std::vector<std::uint8_t> memory(8 * kSector, 0xFF);
  MemoryNorFlash flash(memory);
  GlyphStore store;
  // Four slots, and room for many more records than that.
  ASSERT_EQ(store.Open(flash, {.groupSectors = 4, .slots = 4}), GlyphStoreStatus::kOk);
  std::uint32_t next = 0;
  Model model;
  for (int i = 0; i < 4; ++i) {
    const GlyphKey key = KeyIn(store, 0, next);
    ASSERT_EQ(store.Put(key, ValueOf(key, 20)), GlyphStoreStatus::kOk);
    model.try_emplace(Tuple(key), ValueOf(key, 20));
  }
  const GlyphKey key = KeyIn(store, 0, next);
  ASSERT_EQ(store.Put(key, ValueOf(key, 20)), GlyphStoreStatus::kAside);
  model.try_emplace(Tuple(key), ValueOf(key, 20));
  ExpectHolds(store, model);
  EXPECT_EQ(store.Describe(0).slotsWritten, 4U);
}

TEST(GlyphStore, AnInterruptedEraseCannotChangeTheFirstGlyphsAdvance) {
  // The first record starts at 4080. The erase sets a bit of the advance
  // at 4094 but stops before reaching the header, slot or rest of the record.
  class Interrupted final : public bn::core::NorFlash {
   public:
    explicit Interrupted(std::span<std::uint8_t> bytes) : bytes_(bytes), flash_(bytes) {}
    std::span<const std::uint8_t> Bytes() const noexcept override { return bytes_; }
    bool Write(std::size_t at, std::span<const std::uint8_t> bytes) noexcept override {
      return flash_.Write(at, bytes);
    }
    bool Erase(std::size_t sector) noexcept override {
      bytes_[sector * kSector + 4094] |= 1U;
      return false;
    }

   private:
    std::span<std::uint8_t> bytes_;
    MemoryNorFlash flash_;
  };
  std::vector<std::uint8_t> memory(8 * kSector, 0xFF);
  Interrupted flash(memory);
  GlyphStore store;
  ASSERT_EQ(store.Open(flash), GlyphStoreStatus::kOk);
  const GlyphKey key{.font = 9, .glyph = 42, .size = 30, .rules = 1};
  StoredGlyph glyph;
  glyph.advance = 80;
  glyph.width = 2;
  glyph.height = 2;
  const std::array<std::uint8_t, 1> picture{0x55};
  ASSERT_EQ(store.Put(key, glyph.Head(), picture), GlyphStoreStatus::kOk);
  ASSERT_EQ(memory[4094], 80);
  ASSERT_EQ(store.EraseStep(0), GlyphStoreStatus::kFailed);
  ASSERT_EQ(memory[4094], 81);
  EXPECT_TRUE(store.Find(key).empty());
  GlyphStore restarted;
  ASSERT_EQ(restarted.Open(flash), GlyphStoreStatus::kOk);
  EXPECT_TRUE(restarted.Find(key).empty());
  EXPECT_EQ(restarted.Describe(0).values, 0U);
  ASSERT_EQ(restarted.Put(key, glyph.Head(), picture), GlyphStoreStatus::kOk);
  StoredGlyph read;
  ASSERT_TRUE(StoredGlyph::Read(restarted.Find(key), read));
  EXPECT_EQ(read.advance, glyph.advance);
  EXPECT_TRUE(std::ranges::equal(read.picture, picture));
}

TEST(GlyphStore, ErasesAGroupOneSectorAtATime) {
  std::vector<std::uint8_t> memory(8 * kSector, 0xFF);
  MemoryNorFlash flash(memory);
  GlyphStore store;
  ASSERT_EQ(store.Open(flash, {.groupSectors = 4, .slots = 200}), GlyphStoreStatus::kOk);
  std::uint32_t next = 0;
  GlyphKey last;
  for (GlyphStoreStatus status = GlyphStoreStatus::kOk; status == GlyphStoreStatus::kOk;) {
    last = KeyIn(store, 1, next);
    status = store.Put(last, ValueOf(last, 150));
  }
  const GlyphStoreGroup full = store.Describe(1);
  EXPECT_EQ(full.state, GlyphStoreGroup::State::kOpen);
  EXPECT_GT(full.values, 80U);
  EXPECT_EQ(full.values, full.slotsWritten);
  EXPECT_EQ(full.bytesUsed + full.bytesFree, 4 * kSector);

  EXPECT_EQ(store.EraseStep(1), GlyphStoreStatus::kMore);
  EXPECT_EQ(flash.Erases(), 1U);
  // The group has lost its header and its slots: it holds nothing, and it
  // takes nothing while the rest of it is not erased.
  EXPECT_EQ(store.Describe(1).state, GlyphStoreGroup::State::kUnusable);
  std::uint32_t first = 0;
  const GlyphKey early = KeyIn(store, 1, first);
  EXPECT_TRUE(store.Find(early).empty());
  // Group 0 is the group after group 1, and it had room.
  const GlyphKey fresh = KeyIn(store, 1, next);
  EXPECT_EQ(store.Put(fresh, ValueOf(fresh, 150)), GlyphStoreStatus::kAside);
  EXPECT_EQ(store.LastGroup(), 0U);

  EXPECT_EQ(store.EraseStep(1), GlyphStoreStatus::kMore);
  EXPECT_EQ(store.EraseStep(1), GlyphStoreStatus::kMore);
  EXPECT_EQ(store.EraseStep(1), GlyphStoreStatus::kOk);
  EXPECT_EQ(flash.Erases(), 4U);
  EXPECT_EQ(store.Describe(1).state, GlyphStoreGroup::State::kErased);
  // An erased group needs no erase.
  EXPECT_EQ(store.EraseStep(1), GlyphStoreStatus::kOk);
  EXPECT_EQ(flash.Erases(), 4U);
  const GlyphKey after = KeyIn(store, 1, next);
  ASSERT_EQ(store.Put(after, ValueOf(after, 150)), GlyphStoreStatus::kOk);
  EXPECT_EQ(store.LastGroup(), 1U);
  EXPECT_EQ(store.EraseStep(2), GlyphStoreStatus::kBadShape);
  EXPECT_EQ(flash.Refused(), 0U);
}

// The power fails after every number of bytes that a Put() writes, with the
// byte being written left in several states. Whenever it fails, a store
// opened afterward holds every earlier value unchanged, holds the new value
// whole or not at all, and can store the new value.
void LosePowerDuringAPut(std::size_t earlier, std::size_t length) {
  std::vector<std::uint8_t> start(2 * kSector, 0xFF);
  Model model;
  const GlyphKey fresh{.font = 3, .glyph = 1000, .size = 30, .rules = 1};
  {
    MemoryNorFlash flash(start);
    GlyphStore store;
    ASSERT_EQ(store.Open(flash, kSmall), GlyphStoreStatus::kOk);
    std::uint32_t next = 0;
    for (std::size_t i = 0; i < earlier; ++i) {
      const GlyphKey key = KeyIn(store, store.GroupOf(fresh), next);
      const std::vector<std::uint8_t> value = ValueOf(key, 60 + i);
      ASSERT_EQ(store.Put(key, value), GlyphStoreStatus::kOk);
      model.try_emplace(Tuple(key), value);
    }
  }
  const std::vector<std::uint8_t> value = ValueOf(fresh, length);
  std::size_t failures = 0;
  for (std::size_t cut = 0; cut < 16 + 19 + length + 8 + 1; ++cut) {
    for (const std::uint8_t unwritten :
         {std::uint8_t{0xFF}, std::uint8_t{0x0F}, std::uint8_t{0xA5}, std::uint8_t{0x01}}) {
      std::vector<std::uint8_t> memory = start;
      MemoryNorFlash flash(memory);
      GlyphStore store;
      ASSERT_EQ(store.Open(flash, kSmall), GlyphStoreStatus::kOk);
      flash.CutPowerAfter(cut, unwritten);
      const GlyphStoreStatus status = store.Put(fresh, value);
      if (!flash.PowerIsOff()) {
        ASSERT_EQ(status, GlyphStoreStatus::kOk) << cut;
        continue;
      }
      ++failures;
      ASSERT_EQ(status, GlyphStoreStatus::kFailed) << cut;
      flash.PowerOn();
      GlyphStore after;
      ASSERT_EQ(after.Open(flash, kSmall), GlyphStoreStatus::kOk);
      ExpectHolds(after, model);
      const std::span<const std::uint8_t> found = after.Find(fresh);
      ASSERT_TRUE(found.empty() || Same(found, value)) << "cut after " << cut << " bytes";
      // A header that was cut short leaves the group unusable until it is
      // erased, and the value goes to the next group.
      const GlyphStoreStatus again = after.Put(fresh, value);
      ASSERT_TRUE(again == GlyphStoreStatus::kOk || again == GlyphStoreStatus::kAside ||
                  again == GlyphStoreStatus::kPresent)
          << "cut after " << cut << " bytes: " << bn::draw::GlyphStoreStatusName(again);
      ASSERT_TRUE(Same(after.Find(fresh), value)) << "cut after " << cut << " bytes";
      ExpectHolds(after, model);
      ASSERT_EQ(flash.Refused(), 0U) << "cut after " << cut << " bytes";
    }
  }
  EXPECT_GT(failures, length);
}

TEST(GlyphStore, SurvivesALossOfPowerAtAnyByteOfTheFirstPutIntoAGroup) { LosePowerDuringAPut(0, 70); }
TEST(GlyphStore, SurvivesALossOfPowerAtAnyByteOfALaterPut) { LosePowerDuringAPut(5, 70); }
TEST(GlyphStore, SurvivesALossOfPowerAtAnyByteOfALongPut) { LosePowerDuringAPut(3, 600); }

TEST(GlyphStore, APutThatWasCutShortCostsOnlyItsRoom) {
  std::vector<std::uint8_t> memory(2 * kSector, 0xFF);
  MemoryNorFlash flash(memory);
  GlyphStore store;
  ASSERT_EQ(store.Open(flash, kSmall), GlyphStoreStatus::kOk);
  const GlyphKey first{.font = 1, .glyph = 1, .size = 30, .rules = 1};
  ASSERT_EQ(store.Put(first, ValueOf(first, 100)), GlyphStoreStatus::kOk);
  std::uint32_t next = 2;
  const GlyphKey second = KeyIn(store, store.GroupOf(first), next);
  const std::uint32_t used = store.Describe(store.GroupOf(first)).bytesUsed;
  // The power fails 50 bytes into the record.
  flash.CutPowerAfter(50);
  ASSERT_EQ(store.Put(second, ValueOf(second, 100)), GlyphStoreStatus::kFailed);
  flash.PowerOn();
  ASSERT_EQ(store.Put(second, ValueOf(second, 100)), GlyphStoreStatus::kOk);
  EXPECT_TRUE(Same(store.Find(second), ValueOf(second, 100)));
  // The new record follows the 50 bytes, rounded up to a multiple of four.
  EXPECT_EQ(store.Describe(store.GroupOf(first)).bytesUsed, used + 52 + 120);
  EXPECT_EQ(store.Describe(store.GroupOf(first)).values, 2U);
  EXPECT_EQ(flash.Refused(), 0U);
}

TEST(GlyphStore, ReadsFlashThatHoldsAnythingWithoutLeavingIt) {
  // NOLINTNEXTLINE(bugprone-random-generator-seed): the same bytes every run, so that a failure can be found again.
  std::mt19937 random(7);
  for (int round = 0; round < 40; ++round) {
    // Flash between two margins that nothing may read as a value.
    std::vector<std::uint8_t> memory(6 * kSector);
    for (std::uint8_t& byte : memory) {
      byte = static_cast<std::uint8_t>(Draw(random, 256));
    }
    MemoryNorFlash flash(std::span<std::uint8_t>(memory).subspan(kSector, 4 * kSector));
    GlyphStore store;
    ASSERT_EQ(store.Open(flash, kSmall), GlyphStoreStatus::kOk);
    // Every other round, the groups have their headers, so that the store
    // reads the slots and the records that the bytes happen to form.
    if (round % 2 == 1) {
      for (std::size_t group = 0; group < 4; ++group) {
        const std::array<std::uint8_t, 16> header = {'B',  'N',  'G',  'S',  2,    1,    24,   0,
                                                     0xBD, 0xB1, 0xB8, 0xAC, 0xFD, 0xFE, 0xE7, 0xFF};
        std::ranges::copy(header, memory.begin() + static_cast<std::ptrdiff_t>(kSector + group * kSector));
        // Some slots that lead somewhere, and some erased ones.
        for (std::size_t slot = 0; slot < 24; ++slot) {
          const auto at = memory.begin() + static_cast<std::ptrdiff_t>(kSector + group * kSector + 16 + slot * 8);
          const std::size_t kind = Draw(random, 3);
          if (kind == 0) {
            std::fill_n(at, 8, std::uint8_t{0xFF});
          } else if (kind == 1) {
            at[4] = static_cast<std::uint8_t>(~at[0]);
            at[5] = static_cast<std::uint8_t>(~at[1]);
            at[6] = static_cast<std::uint8_t>(~at[2]);
            at[7] = static_cast<std::uint8_t>(~at[3]);
          }
        }
      }
    }
    const std::uint8_t* const begin = flash.Bytes().data();
    const std::uint8_t* const end = begin + flash.Bytes().size();
    for (std::uint32_t glyph = 0; glyph < 3000; ++glyph) {
      const GlyphKey key{.font = static_cast<std::uint32_t>(round), .glyph = glyph, .size = 30, .rules = 1};
      const std::span<const std::uint8_t> found = store.Find(key);
      ASSERT_LE(store.LastSteps(), 2 * GlyphStore::kMostProbes);
      if (!found.empty()) {
        ASSERT_GE(found.data(), begin);
        ASSERT_LE(found.data() + found.size(), end);
        ASSERT_LE(found.size(), GlyphStore::kMostValueBytes);
      }
    }
    // Storing never needs a bit set again, whatever the groups hold, and a
    // value that the store accepts is the key's value from then on.
    for (std::uint32_t glyph = 0; glyph < 60; ++glyph) {
      const GlyphKey key{.font = 0xF00DU, .glyph = glyph, .size = 30, .rules = 1};
      const std::vector<std::uint8_t> value = ValueOf(key, 40);
      const GlyphStoreStatus status = store.Put(key, value);
      if (status == GlyphStoreStatus::kOk || status == GlyphStoreStatus::kAside) {
        ASSERT_TRUE(Same(store.Find(key), value));
      } else {
        ASSERT_TRUE(status == GlyphStoreStatus::kFull || status == GlyphStoreStatus::kPresent)
            << bn::draw::GlyphStoreStatusName(status);
      }
    }
    ASSERT_EQ(flash.Refused(), 0U);
  }
}

TEST(GlyphStore, TakesNothingInFlashOfAnotherLayoutUntilItIsErased) {
  std::vector<std::uint8_t> memory(4 * kSector, 0xFF);
  MemoryNorFlash flash(memory);
  GlyphStore other;
  ASSERT_EQ(other.Open(flash, {.groupSectors = 1, .slots = 100}), GlyphStoreStatus::kOk);
  for (std::uint32_t glyph = 0; glyph < 40; ++glyph) {
    const GlyphKey key{.font = 1, .glyph = glyph, .size = 30, .rules = 1};
    ASSERT_EQ(other.Put(key, ValueOf(key, 50)), GlyphStoreStatus::kOk);
  }
  GlyphStore store;
  ASSERT_EQ(store.Open(flash, kSmall), GlyphStoreStatus::kOk);
  const GlyphKey key{.font = 1, .glyph = 3, .size = 30, .rules = 1};
  EXPECT_TRUE(store.Find(key).empty());
  EXPECT_EQ(store.Describe(store.GroupOf(key)).state, GlyphStoreGroup::State::kUnusable);
  EXPECT_EQ(store.Put(key, ValueOf(key, 50)), GlyphStoreStatus::kFull);
  ASSERT_EQ(store.EraseStep(store.GroupOf(key)), GlyphStoreStatus::kOk);
  EXPECT_EQ(store.Put(key, ValueOf(key, 50)), GlyphStoreStatus::kOk);
  EXPECT_TRUE(Same(store.Find(key), ValueOf(key, 50)));
}

TEST(GlyphStore, RejectsAShapeThatAStoreCannotHave) {
  std::vector<std::uint8_t> memory(8 * kSector, 0xFF);
  MemoryNorFlash flash(memory);
  GlyphStore store;
  EXPECT_EQ(store.Open(flash, {.groupSectors = 0, .slots = 10}), GlyphStoreStatus::kBadShape);
  EXPECT_EQ(store.Open(flash, {.groupSectors = 1, .slots = 0}), GlyphStoreStatus::kBadShape);
  EXPECT_EQ(store.Open(flash, {.groupSectors = 2, .slots = 511}), GlyphStoreStatus::kBadShape);
  // A table that leaves no room for a record.
  EXPECT_EQ(store.Open(flash, {.groupSectors = 1, .slots = 510}), GlyphStoreStatus::kBadShape);
  // A group larger than the flash.
  EXPECT_EQ(store.Open(flash, {.groupSectors = 9, .slots = 100}), GlyphStoreStatus::kBadShape);
  EXPECT_FALSE(store.IsOpen());
  const GlyphKey key{.font = 1, .glyph = 1, .size = 30, .rules = 1};
  EXPECT_TRUE(store.Find(key).empty());
  EXPECT_EQ(store.Put(key, ValueOf(key, 10)), GlyphStoreStatus::kNotOpen);
  EXPECT_EQ(store.EraseStep(0), GlyphStoreStatus::kNotOpen);
  EXPECT_EQ(store.Open(flash, {.groupSectors = 8, .slots = 510}), GlyphStoreStatus::kOk);
  EXPECT_EQ(store.Groups(), 1U);
}

TEST(GlyphStore, RejectsAValueThatNoGroupCouldHold) {
  std::vector<std::uint8_t> memory(16 * kSector, 0xFF);
  MemoryNorFlash flash(memory);
  GlyphStore store;
  ASSERT_EQ(store.Open(flash, {.groupSectors = 8, .slots = 508}), GlyphStoreStatus::kOk);
  const GlyphKey key{.font = 1, .glyph = 1, .size = 30, .rules = 1};
  EXPECT_EQ(store.Put(key, {}), GlyphStoreStatus::kBadValue);
  EXPECT_EQ(store.Put(key, ValueOf(key, GlyphStore::kMostValueBytes + 1)), GlyphStoreStatus::kBadValue);
  EXPECT_EQ(flash.Writes(), 0U);
  // The longest value fits a group of the usual size.
  const std::vector<std::uint8_t> longest = ValueOf(key, GlyphStore::kMostValueBytes);
  ASSERT_EQ(store.Put(key, longest), GlyphStoreStatus::kOk);
  EXPECT_TRUE(Same(store.Find(key), longest));

  GlyphStore small;
  ASSERT_EQ(small.Open(flash, kSmall), GlyphStoreStatus::kOk);
  // A group of one sector with 24 slots has 3,888 bytes for its records.
  EXPECT_EQ(small.Put(key, ValueOf(key, 3888 - 19 + 1)), GlyphStoreStatus::kBadValue);
}

TEST(GlyphStore, LeavesAloneTheFlashBeyondItsGroups) {
  std::vector<std::uint8_t> memory((GlyphStore::kMostGroups + 3) * kSector, 0xFF);
  MemoryNorFlash flash(memory);
  GlyphStore store;
  ASSERT_EQ(store.Open(flash, kSmall), GlyphStoreStatus::kOk);
  EXPECT_EQ(store.Groups(), GlyphStore::kMostGroups);
  for (std::uint32_t glyph = 0; glyph < 1500; ++glyph) {
    const GlyphKey key{.font = 2, .glyph = glyph, .size = 30, .rules = 1};
    const GlyphStoreStatus status = store.Put(key, ValueOf(key, 100));
    ASSERT_TRUE(status == GlyphStoreStatus::kOk || status == GlyphStoreStatus::kAside) << glyph;
  }
  EXPECT_TRUE(std::ranges::all_of(std::span(memory).subspan(GlyphStore::kMostGroups * kSector),
                                  [](std::uint8_t byte) { return byte == 0xFF; }));
}

TEST(GlyphStore, FailsWhenTheFlashDoesNotHoldWhatWasWritten) {
  // Flash that reports a write as done and stores nothing.
  class Forgetful final : public bn::core::NorFlash {
   public:
    explicit Forgetful(std::span<const std::uint8_t> bytes) : bytes_(bytes) {}
    std::span<const std::uint8_t> Bytes() const noexcept override { return bytes_; }
    bool Write(std::size_t, std::span<const std::uint8_t>) noexcept override { return true; }
    bool Erase(std::size_t) noexcept override { return false; }

   private:
    std::span<const std::uint8_t> bytes_;
  };
  const std::vector<std::uint8_t> memory(2 * kSector, 0xFF);
  Forgetful flash(memory);
  GlyphStore store;
  ASSERT_EQ(store.Open(flash, kSmall), GlyphStoreStatus::kOk);
  const GlyphKey key{.font = 1, .glyph = 1, .size = 30, .rules = 1};
  EXPECT_EQ(store.Put(key, ValueOf(key, 10)), GlyphStoreStatus::kFailed);
  EXPECT_TRUE(store.Find(key).empty());
  // An erased group needs no erase, so nothing fails.
  EXPECT_EQ(store.EraseStep(0), GlyphStoreStatus::kOk);
}

// What follows writes groups by hand, from the layout that draw/glyph_store.h
// states, to test what the store accepts in flash that it did not write.

std::array<std::uint8_t, 12> BytesOf(const GlyphKey& key) {
  std::array<std::uint8_t, 12> bytes{};
  bn::core::StoreLe32(bytes, 0, key.font);
  bn::core::StoreLe32(bytes, 4, key.glyph);
  bn::core::StoreLe16(bytes, 8, key.size);
  bn::core::StoreLe16(bytes, 10, key.rules);
  return bytes;
}

// A key's tag, and the slot at which a search for it begins.
struct Place {
  std::uint16_t tag = 0;
  std::size_t slot = 0;
  bool operator==(const Place&) const = default;
  auto operator<=>(const Place&) const = default;
};

Place PlaceOf(const GlyphKey& key, std::size_t slots) {
  constexpr std::array<std::uint8_t, 1> kMore = {0x5A};
  const std::uint32_t second = bn::core::Crc32(kMore, bn::core::Crc32(BytesOf(key)));
  return {.tag = static_cast<std::uint16_t>(second & 0xFFFFU), .slot = (second >> 16U) % slots};
}

void WriteHeader(std::span<std::uint8_t> group, GlyphStoreShape shape) {
  const std::array<std::uint8_t, 8> header = {'B',
                                              'N',
                                              'G',
                                              'S',
                                              2,
                                              shape.groupSectors,
                                              static_cast<std::uint8_t>(shape.slots & 0xFFU),
                                              static_cast<std::uint8_t>(shape.slots >> 8U)};
  for (std::size_t i = 0; i < header.size(); ++i) {
    group[i] = header[i];
    group[header.size() + i] = static_cast<std::uint8_t>(~header[i]);
  }
}

void WriteSlot(std::span<std::uint8_t> group, std::size_t slot, std::uint16_t tag, std::size_t at) {
  const std::span<std::uint8_t> entry = group.subspan(16 + slot * 8, 8);
  bn::core::StoreLe16(entry, 0, tag);
  bn::core::StoreLe16(entry, 2, static_cast<std::uint16_t>(at / 4));
  for (std::size_t i = 0; i < 4; ++i) {
    entry[4 + i] = static_cast<std::uint8_t>(~entry[i]);
  }
}

// Writes a record and returns where it ends.
std::size_t WriteRecord(std::span<std::uint8_t> group, std::size_t at, const GlyphKey& key,
                        std::span<const std::uint8_t> value) {
  std::ranges::copy(BytesOf(key), group.begin() + static_cast<std::ptrdiff_t>(at));
  bn::core::StoreLe16(group, at + 12, static_cast<std::uint16_t>(value.size()));
  std::ranges::copy(value, group.begin() + static_cast<std::ptrdiff_t>(at + 14));
  const std::size_t checked = 14 + value.size();
  bn::core::StoreLe32(group, at + checked, bn::core::Crc32(group.subspan(at, checked)));
  group[at + checked + 4] = 0;
  return at + checked + 5;
}

// One group of kSmall's shape that holds a value of 20 bytes for a key, as
// the store itself would have written it. The record begins where the table
// ends, at byte 208.
constexpr GlyphKey kByHand{.font = 3, .glyph = 77, .size = 30, .rules = 1};
constexpr std::size_t kTableEnd = 208;

std::vector<std::uint8_t> GroupByHand() {
  std::vector<std::uint8_t> memory(kSector, 0xFF);
  WriteHeader(memory, kSmall);
  WriteRecord(memory, kTableEnd, kByHand, ValueOf(kByHand, 20));
  const Place place = PlaceOf(kByHand, kSmall.slots);
  WriteSlot(memory, place.slot, place.tag, kTableEnd);
  return memory;
}

TEST(GlyphStore, FindsAValueInAGroupWrittenFromTheLayout) {
  std::vector<std::uint8_t> memory = GroupByHand();
  MemoryNorFlash flash(memory);
  GlyphStore store;
  ASSERT_EQ(store.Open(flash, kSmall), GlyphStoreStatus::kOk);
  EXPECT_TRUE(Same(store.Find(kByHand), ValueOf(kByHand, 20)));
  EXPECT_EQ(store.LastSteps(), 1U);
  const GlyphStoreGroup group = store.Describe(0);
  EXPECT_EQ(group.state, GlyphStoreGroup::State::kOpen);
  EXPECT_EQ(group.slotsWritten, 1U);
  EXPECT_EQ(group.values, 1U);
  EXPECT_EQ(group.bytesUsed, kTableEnd + 40);
  // The store writes the same bytes into an erased group.
  std::vector<std::uint8_t> written(kSector, 0xFF);
  MemoryNorFlash other(written);
  GlyphStore second;
  ASSERT_EQ(second.Open(other, kSmall), GlyphStoreStatus::kOk);
  ASSERT_EQ(second.Put(kByHand, ValueOf(kByHand, 20)), GlyphStoreStatus::kOk);
  EXPECT_EQ(written, memory);
}

TEST(GlyphStore, ASlotWithoutItsComplementLeadsNowhere) {
  // What a loss of power leaves after half of a slot's bytes.
  std::vector<std::uint8_t> memory = GroupByHand();
  const std::size_t slot = PlaceOf(kByHand, kSmall.slots).slot;
  std::fill_n(memory.begin() + static_cast<std::ptrdiff_t>(16 + slot * 8 + 4), 4, std::uint8_t{0xFF});
  MemoryNorFlash flash(memory);
  GlyphStore store;
  ASSERT_EQ(store.Open(flash, kSmall), GlyphStoreStatus::kOk);
  EXPECT_TRUE(store.Find(kByHand).empty());
  EXPECT_EQ(store.Describe(0).slotsWritten, 1U);
  EXPECT_EQ(store.Describe(0).values, 0U);
  // The key takes the next slot, and the room after the record.
  ASSERT_EQ(store.Put(kByHand, ValueOf(kByHand, 9)), GlyphStoreStatus::kOk);
  EXPECT_TRUE(Same(store.Find(kByHand), ValueOf(kByHand, 9)));
  EXPECT_EQ(store.LastSteps(), 2U);
  EXPECT_EQ(flash.Refused(), 0U);
}

TEST(GlyphStore, AHeaderWithoutItsComplementIsNoHeader) {
  for (const std::size_t at : {8U, 11U, 13U, 15U}) {
    std::vector<std::uint8_t> memory = GroupByHand();
    memory[at] ^= 0x10U;
    MemoryNorFlash flash(memory);
    GlyphStore store;
    ASSERT_EQ(store.Open(flash, kSmall), GlyphStoreStatus::kOk);
    EXPECT_TRUE(store.Find(kByHand).empty()) << at;
    EXPECT_EQ(store.Describe(0).state, GlyphStoreGroup::State::kUnusable) << at;
    EXPECT_EQ(store.Put(kByHand, ValueOf(kByHand, 9)), GlyphStoreStatus::kFull) << at;
    EXPECT_EQ(flash.Writes(), 0U) << at;
  }
}

TEST(GlyphStore, ARecordWithoutItsEndMarkIsNoValue) {
  for (const std::uint8_t mark : {std::uint8_t{0xFF}, std::uint8_t{0x01}}) {
    std::vector<std::uint8_t> memory = GroupByHand();
    memory[kTableEnd + 14 + 20 + 4] = mark;
    MemoryNorFlash flash(memory);
    GlyphStore store;
    ASSERT_EQ(store.Open(flash, kSmall), GlyphStoreStatus::kOk);
    EXPECT_TRUE(store.Find(kByHand).empty());
    EXPECT_EQ(store.Describe(0).values, 0U);
  }
}

TEST(GlyphStore, ASlotThatPointsIntoTheTableLeadsNowhere) {
  // A whole record where slots 10 to 14 would be, and a slot that leads to
  // it. A key whose search begins before them, so that the search meets its
  // own slot first.
  GlyphKey key{.font = 3, .glyph = 0, .size = 30, .rules = 1};
  while (PlaceOf(key, kSmall.slots).slot >= 10) {
    ++key.glyph;
  }
  const Place place = PlaceOf(key, kSmall.slots);
  for (const std::size_t at : {std::size_t{16 + 10 * 8}, kTableEnd - 4, kTableEnd}) {
    std::vector<std::uint8_t> memory(kSector, 0xFF);
    WriteHeader(memory, kSmall);
    WriteRecord(memory, at, key, ValueOf(key, 20));
    WriteSlot(memory, place.slot, place.tag, at);
    MemoryNorFlash flash(memory);
    GlyphStore store;
    ASSERT_EQ(store.Open(flash, kSmall), GlyphStoreStatus::kOk);
    EXPECT_EQ(Same(store.Find(key), ValueOf(key, 20)), at == kTableEnd) << at;
    EXPECT_EQ(store.Find(key).empty(), at != kTableEnd) << at;
  }
}

TEST(GlyphStore, ARecordThatRunsPastItsGroupIsNoValue) {
  const Place place = PlaceOf(kByHand, kSmall.slots);
  // The last record that a group has room for ends with the group's last
  // byte. A longer value has the end of its record in the next group, which
  // here holds the bytes that the record would end with: the rest of its
  // checksum and its end mark.
  for (const std::size_t length : {1U, 2U, 3U}) {
    std::vector<std::uint8_t> memory(2 * kSector, 0x00);
    std::fill_n(memory.begin(), kSector, std::uint8_t{0xFF});
    const std::span<std::uint8_t> group = std::span<std::uint8_t>(memory).first(kSector);
    WriteHeader(group, kSmall);
    const std::size_t at = kSector - 20;
    WriteRecord(memory, at, kByHand, ValueOf(kByHand, length));
    WriteSlot(group, place.slot, place.tag, at);
    MemoryNorFlash flash(group);
    GlyphStore store;
    ASSERT_EQ(store.Open(flash, kSmall), GlyphStoreStatus::kOk);
    EXPECT_EQ(store.Find(kByHand).size(), length == 1 ? 1U : 0U) << length;
  }
  // A record whose key and length do not fit before the group's end.
  for (const std::size_t at : {kSector - 12, kSector - 8, kSector - 4}) {
    std::vector<std::uint8_t> memory(2 * kSector, 0x00);
    std::fill_n(memory.begin(), kSector, std::uint8_t{0xFF});
    const std::span<std::uint8_t> group = std::span<std::uint8_t>(memory).first(kSector);
    WriteHeader(group, kSmall);
    const std::array<std::uint8_t, 12> bytes = BytesOf(kByHand);
    std::copy_n(bytes.begin(), kSector - at, group.begin() + static_cast<std::ptrdiff_t>(at));
    WriteSlot(group, place.slot, place.tag, at);
    MemoryNorFlash flash(group);
    GlyphStore store;
    ASSERT_EQ(store.Open(flash, kSmall), GlyphStoreStatus::kOk);
    EXPECT_TRUE(store.Find(kByHand).empty()) << at;
  }
}

TEST(GlyphStore, ExaminesNoMoreThanTheMostSlotsOfAGroupWhoseSlotsAreAllWritten) {
  // A hundred slots that a loss of power cut short: none is erased, and none
  // leads anywhere.
  constexpr GlyphStoreShape kShape{.groupSectors = 1, .slots = 100};
  std::vector<std::uint8_t> memory(2 * kSector, 0xFF);
  for (std::size_t group = 0; group < 2; ++group) {
    const std::span<std::uint8_t> bytes = std::span<std::uint8_t>(memory).subspan(group * kSector, kSector);
    WriteHeader(bytes, kShape);
    std::fill_n(bytes.begin() + 16, 100 * 8, std::uint8_t{0x00});
  }
  MemoryNorFlash flash(memory);
  GlyphStore store;
  ASSERT_EQ(store.Open(flash, kShape), GlyphStoreStatus::kOk);
  for (std::uint32_t glyph = 0; glyph < 50; ++glyph) {
    const GlyphKey key{.font = 1, .glyph = glyph, .size = 30, .rules = 1};
    EXPECT_TRUE(store.Find(key).empty());
    EXPECT_EQ(store.LastSteps(), 2 * GlyphStore::kMostProbes);
    EXPECT_EQ(store.Put(key, ValueOf(key, 10)), GlyphStoreStatus::kFull);
    EXPECT_EQ(store.LastSteps(), 2 * GlyphStore::kMostProbes);
  }
  EXPECT_EQ(flash.Writes(), 0U);
  EXPECT_EQ(store.Describe(0).slotsWritten, 100U);
  EXPECT_EQ(store.Describe(0).values, 0U);
}

TEST(GlyphStore, TellsApartTwoKeysWithTheSameTagAndTheSameSlot) {
  // The first two keys of a font that share both.
  std::map<Place, std::uint32_t> seen;
  GlyphKey first{.font = 5, .glyph = 0, .size = 30, .rules = 1};
  GlyphKey second = first;
  for (std::uint32_t glyph = 0; glyph < 200000; ++glyph) {
    second.glyph = glyph;
    const auto [at, added] = seen.emplace(PlaceOf(second, kSmall.slots), glyph);
    if (!added) {
      first.glyph = at->second;
      break;
    }
  }
  ASSERT_NE(first, second);
  ASSERT_EQ(PlaceOf(first, kSmall.slots), PlaceOf(second, kSmall.slots));

  std::vector<std::uint8_t> memory(kSector, 0xFF);
  MemoryNorFlash flash(memory);
  GlyphStore store;
  ASSERT_EQ(store.Open(flash, kSmall), GlyphStoreStatus::kOk);
  ASSERT_EQ(store.Put(first, ValueOf(first, 30)), GlyphStoreStatus::kOk);
  EXPECT_TRUE(store.Find(second).empty());
  EXPECT_EQ(store.LastSteps(), 2U);
  ASSERT_EQ(store.Put(second, ValueOf(second, 40)), GlyphStoreStatus::kOk);
  EXPECT_TRUE(Same(store.Find(first), ValueOf(first, 30)));
  EXPECT_EQ(store.LastSteps(), 1U);
  EXPECT_TRUE(Same(store.Find(second), ValueOf(second, 40)));
  EXPECT_EQ(store.LastSteps(), 2U);
  EXPECT_EQ(store.Describe(0).values, 2U);
}

TEST(GlyphStore, FailsAPutWhenTheFlashDropsAnyOneOfItsWrites) {
  // Flash that reports one write as done and stores nothing of it.
  class Dropping final : public bn::core::NorFlash {
   public:
    Dropping(MemoryNorFlash& flash, std::size_t drop) : flash_(&flash), drop_(drop) {}
    std::span<const std::uint8_t> Bytes() const noexcept override { return flash_->Bytes(); }
    bool Write(std::size_t at, std::span<const std::uint8_t> bytes) noexcept override {
      return ++writes_ == drop_ || flash_->Write(at, bytes);
    }
    bool Erase(std::size_t sector) noexcept override { return flash_->Erase(sector); }

   private:
    MemoryNorFlash* flash_;
    std::size_t drop_;
    std::size_t writes_ = 0;
  };
  const GlyphKey key{.font = 1, .glyph = 1, .size = 30, .rules = 1};
  const GlyphKey later{.font = 1, .glyph = 2, .size = 30, .rules = 1};
  // A value of 300 bytes takes a header, two writes of its record and a
  // slot.
  for (std::size_t drop = 1; drop <= 4; ++drop) {
    std::vector<std::uint8_t> memory(kSector, 0xFF);
    MemoryNorFlash memoryFlash(memory);
    Dropping flash(memoryFlash, drop);
    GlyphStore store;
    ASSERT_EQ(store.Open(flash, kSmall), GlyphStoreStatus::kOk);
    EXPECT_EQ(store.Put(key, ValueOf(key, 300)), GlyphStoreStatus::kFailed) << drop;
    EXPECT_TRUE(store.Find(key).empty()) << drop;
    EXPECT_EQ(store.Describe(0).values, 0U) << drop;
    // The store goes on from what the flash holds.
    ASSERT_EQ(store.Put(later, ValueOf(later, 300)), GlyphStoreStatus::kOk) << drop;
    ASSERT_EQ(store.Put(key, ValueOf(key, 50)), GlyphStoreStatus::kOk) << drop;
    EXPECT_TRUE(Same(store.Find(later), ValueOf(later, 300))) << drop;
    EXPECT_TRUE(Same(store.Find(key), ValueOf(key, 50))) << drop;
    EXPECT_EQ(memoryFlash.Refused(), 0U) << drop;
  }
}

TEST(GlyphStore, NamesEveryStatus) {
  EXPECT_STREQ(bn::draw::GlyphStoreStatusName(GlyphStoreStatus::kOk), "ok");
  EXPECT_STREQ(bn::draw::GlyphStoreStatusName(GlyphStoreStatus::kFull), "full");
  EXPECT_STREQ(bn::draw::GlyphStoreStatusName(GlyphStoreStatus::kMore), "more to erase");
}

TEST(StoredGlyph, ReadsWhatItsHeadAndPictureStore) {
  const std::vector<std::uint8_t> picture(bn::draw::PictureBytes(13, 21), 0x6C);
  const StoredGlyph glyph{.advance = 517,
                          .width = 13,
                          .height = 21,
                          .left = -2,
                          .top = 19,
                          .leftMoved = -31,
                          .rightMoved = 12,
                          .picture = picture};
  std::vector<std::uint8_t> value;
  const std::array<std::uint8_t, StoredGlyph::kHeadBytes> head = glyph.Head();
  value.insert(value.end(), head.begin(), head.end());
  value.insert(value.end(), picture.begin(), picture.end());
  StoredGlyph read;
  ASSERT_TRUE(StoredGlyph::Read(value, read));
  EXPECT_EQ(read.advance, 517U);
  EXPECT_EQ(read.width, 13U);
  EXPECT_EQ(read.height, 21U);
  EXPECT_EQ(read.left, -2);
  EXPECT_EQ(read.top, 19);
  EXPECT_EQ(read.leftMoved, -31);
  EXPECT_EQ(read.rightMoved, 12);
  EXPECT_EQ(read.picture.data(), value.data() + 8);
  EXPECT_EQ(read.picture.size(), picture.size());

  // A value of any other length is not a glyph.
  value.push_back(0);
  EXPECT_FALSE(StoredGlyph::Read(value, read));
  value.resize(value.size() - 2);
  EXPECT_FALSE(StoredGlyph::Read(value, read));
  EXPECT_FALSE(StoredGlyph::Read(std::span(value).first(7), read));
  // A glyph with nothing to draw is its eight bytes.
  StoredGlyph space;
  space.advance = 30;
  const std::array<std::uint8_t, StoredGlyph::kHeadBytes> spaceHead = space.Head();
  ASSERT_TRUE(StoredGlyph::Read(spaceHead, read));
  EXPECT_EQ(read.advance, 30U);
  EXPECT_TRUE(read.picture.empty());
}

}  // namespace
