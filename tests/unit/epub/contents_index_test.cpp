#include "epub/contents_index.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <string>
#include <string_view>
#include <vector>

#include "bundle_builder.h"
#include "core/block_file.h"
#include "core/storage.h"
#include "epub/book_bundle.h"
#include "epub/bundle.h"
#include "storage_fakes.h"

namespace {

using bn::epub::BundleStatus;
using bn::epub::ContentsEntry;
using bn::epub::ContentsIndex;
using bn::test::BookContentsEntry;

// The bundle of a book with eight empty chapters and the given table of
// contents, and an index of that table.
struct Fixture {
  explicit Fixture(const std::vector<BookContentsEntry>& contents) {
    EXPECT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
    EXPECT_TRUE(bn::test::WriteBundle(storage, "/b", std::vector<bn::test::BookChapter>(8), 700, {}, {}, {},
                                      {.title = "", .contents = contents}));
    Open();
  }
  void Open() {
    EXPECT_EQ(file.Open(storage, "/b", bn::core::OpenMode::kRead), bn::core::StorageStatus::kOk);
    EXPECT_EQ(bundle.Open(file), BundleStatus::kOk);
  }
  // Builds the index for `document`, and returns how many steps it took.
  std::size_t Build(std::size_t document = 0) {
    index.Begin(bundle, document);
    std::size_t steps = 1;
    while (index.Step()) {
      ++steps;
    }
    return steps;
  }
  std::string Label(std::size_t which, std::size_t most = 100) {
    const std::expected<ContentsEntry, BundleStatus> entry = index.Read(which);
    if (!entry) {
      return "none";
    }
    std::vector<char> room(most);
    return std::string(index.ReadLabel(*entry, room).value_or("not read"));
  }

  bn::test::FakeStorage storage;
  alignas(4) std::array<std::uint8_t, 4096> fileBuffer{};
  bn::core::BlockFile file{fileBuffer};
  alignas(4) std::array<std::uint8_t, bn::epub::kBundlePageBytes> page{};
  bn::epub::Bundle bundle{page};
  ContentsIndex index;
};

// Returns `count` entries, each with a different label. The labels differ in
// length, and half of the entries have an id.
std::vector<BookContentsEntry> Many(std::size_t count) {
  std::vector<BookContentsEntry> entries;
  entries.reserve(count);
  for (std::size_t i = 0; i < count; ++i) {
    entries.push_back({.depth = static_cast<std::uint8_t>(i % 3),
                       .document = static_cast<std::uint16_t>(i * 8 / count),
                       .id = i % 2 == 0 ? "" : "p" + std::to_string(i),
                       .label = "entry " + std::to_string(i) + std::string(i % 7, '.')});
  }
  return entries;
}

TEST(ContentsIndex, ReadsAnEntrysDepthItsDocumentItsIdAndItsLabel) {
  Fixture fixture({{.depth = 0, .document = 2, .id = "", .label = "Part One"},
                   {.depth = 1, .document = 3, .id = "chapter-1", .label = "Chapter 1"},
                   {.depth = 0, .document = bn::epub::kBundleNoChapter, .id = "", .label = "Notes"}});
  fixture.Build();
  EXPECT_EQ(fixture.index.Status(), BundleStatus::kOk);
  ASSERT_EQ(fixture.index.Count(), 3U);
  const ContentsEntry part = fixture.index.Read(0).value_or(ContentsEntry{});
  EXPECT_EQ(part.depth, 0U);
  EXPECT_EQ(part.document, 2U);
  EXPECT_EQ(part.idBytes, 0U);
  const ContentsEntry chapter = fixture.index.Read(1).value_or(ContentsEntry{});
  EXPECT_EQ(chapter.depth, 1U);
  EXPECT_EQ(chapter.document, 3U);
  std::array<char, 255> room{};
  EXPECT_EQ(fixture.index.ReadId(chapter, room), "chapter-1");
  EXPECT_EQ(fixture.index.ReadLabel(chapter, room), "Chapter 1");
  EXPECT_EQ(fixture.index.Read(2).value_or(ContentsEntry{}).document, bn::epub::kBundleNoChapter);
  EXPECT_EQ(fixture.Label(2), "Notes");
  // ReadLabel() reads only as much of a label as fits.
  EXPECT_EQ(fixture.Label(0, 6), "Part O");
  EXPECT_EQ(fixture.index.Read(3), std::unexpected(BundleStatus::kMisused));
}

TEST(ContentsIndex, HasNoEntriesForABookWithNone) {
  Fixture fixture({});
  EXPECT_EQ(fixture.Build(), 1U);
  EXPECT_EQ(fixture.index.Status(), BundleStatus::kOk);
  EXPECT_EQ(fixture.index.Count(), 0U);
  EXPECT_EQ(fixture.index.Nearest(), 0U);
}

TEST(ContentsIndex, ReadsAnyEntryOfAListLongerThanThePositionsItKeeps) {
  for (const std::size_t count : {ContentsIndex::kPositions, ContentsIndex::kPositions + 1, std::size_t{2000}}) {
    const std::vector<BookContentsEntry> entries = Many(count);
    Fixture fixture(entries);
    EXPECT_EQ(fixture.Build(), (count / ContentsIndex::kEntriesPerStep) + 1);
    ASSERT_EQ(fixture.index.Count(), count);
    for (std::size_t i = 0; i < count; ++i) {
      ASSERT_EQ(fixture.Label(i), entries[i].label) << i << " of " << count;
    }
    for (std::size_t i = count; i-- > 0;) {
      ASSERT_EQ(fixture.Label(i), entries[i].label) << i << " of " << count << ", backward";
    }
    for (std::size_t i = 0; i < count; ++i) {
      const std::size_t which = (i * 1009) % count;
      ASSERT_EQ(fixture.Label(which), entries[which].label) << which << " of " << count << ", far apart";
    }
  }
}

TEST(ContentsIndex, ReadsTheStartsOfNoMoreEntriesThanItStates) {
  // The file's buffer is one sector, and each entry is longer than a sector, so
  // each start needs a read of storage, and the reads count the entries.
  std::vector<BookContentsEntry> entries = Many(1000);
  for (BookContentsEntry& entry : entries) {
    entry.label = std::string(600, 'x');
  }
  Fixture fixture(entries);
  alignas(4) std::array<std::uint8_t, 512> sector{};
  bn::core::BlockFile file{sector};
  ASSERT_EQ(file.Open(fixture.storage, "/b", bn::core::OpenMode::kRead), bn::core::StorageStatus::kOk);
  ASSERT_EQ(fixture.bundle.Open(file), BundleStatus::kOk);
  fixture.Build();
  constexpr std::size_t kMost = ContentsIndex::MostEntriesFor(1000);
  EXPECT_EQ(kMost, 8U);
  std::size_t most = 0;
  for (std::size_t i = 0; i < 1000; ++i) {
    const std::size_t which = (i * 613) % 1000;
    const std::size_t reads = fixture.storage.reads.size();
    ASSERT_TRUE(fixture.index.Read(which).has_value());
    most = std::max(most, fixture.storage.reads.size() - reads);
    // A second read of the same entry does not read storage.
    const std::size_t again = fixture.storage.reads.size();
    ASSERT_TRUE(fixture.index.Read(which).has_value());
    ASSERT_EQ(fixture.storage.reads.size(), again);
  }
  // An entry's start can span two sectors, and then needs two reads.
  EXPECT_GE(most, kMost - 1);
  EXPECT_LE(most, kMost * 2);
  // If the test reads the entries in order, the index reads each start once.
  const std::size_t reads = fixture.storage.reads.size();
  for (std::size_t i = 0; i < 1000; ++i) {
    ASSERT_TRUE(fixture.index.Read(i).has_value());
  }
  EXPECT_LE(fixture.storage.reads.size() - reads, 2000U);
}

TEST(ContentsIndex, FindsTheEntryNearestToTheStartOfADocument) {
  Fixture fixture({{.depth = 0, .document = bn::epub::kBundleNoChapter, .id = "", .label = "a heading"},
                   {.depth = 1, .document = 2, .id = "", .label = "two"},
                   {.depth = 1, .document = 2, .id = "later", .label = "two, later"},
                   {.depth = 0, .document = 5, .id = "", .label = "five"},
                   {.depth = 1, .document = 5, .id = "later", .label = "five, later"},
                   // A document that the contents list out of order.
                   {.depth = 0, .document = 1, .id = "", .label = "one"}});
  // No entry points into documents 0, 3, 4, 6, and 7. Document 0 has no earlier
  // document either, and so gets entry 0.
  const std::vector<std::size_t> wanted = {0, 5, 1, 2, 2, 3, 4, 4};
  for (std::size_t document = 0; document < wanted.size(); ++document) {
    fixture.Build(document);
    EXPECT_EQ(fixture.index.Nearest(), wanted[document]) << "document " << document;
  }
}

TEST(ContentsIndex, HasTheEntriesBeforeOneThatDoesNotFitInTheTable) {
  // The second byte of an entry is the length of its id. A changed bit there
  // makes the last entry's id extend past the end of the table.
  const std::vector<BookContentsEntry> entries = {{.depth = 0, .document = 0, .id = "", .label = "one"},
                                                  {.depth = 0, .document = 1, .id = "", .label = "two"},
                                                  {.depth = 0, .document = 2, .id = "", .label = ""}};
  Fixture fixture(entries);
  fixture.bundle.Close();
  fixture.file.Close();
  ASSERT_TRUE(bn::test::FlipTableBit(fixture.storage, "/b", bn::epub::BundleTable::kContents, (2 * (6 + 3)) + 1));
  fixture.Open();
  fixture.Build(2);
  EXPECT_EQ(fixture.index.Status(), BundleStatus::kDamaged);
  ASSERT_EQ(fixture.index.Count(), 2U);
  EXPECT_EQ(fixture.Label(1), "two");
  EXPECT_EQ(fixture.index.Nearest(), 1U);
}

TEST(ContentsIndex, HasTheEntriesBeforeOneThatTheCardFailsToRead) {
  // The table spans several of the file's blocks, so a later step has to read
  // storage.
  const std::vector<BookContentsEntry> entries = Many(1000);
  Fixture fixture(entries);
  fixture.index.Begin(fixture.bundle, 0);
  ASSERT_TRUE(fixture.index.Step());
  fixture.storage.failReads = true;
  while (fixture.index.Step()) {
  }
  EXPECT_EQ(fixture.index.Status(), BundleStatus::kStoreFailed);
  const std::size_t count = fixture.index.Count();
  EXPECT_GE(count, ContentsIndex::kEntriesPerStep);
  EXPECT_LT(count, 1000U);
  fixture.storage.failReads = false;
  ASSERT_EQ(fixture.file.Reopen(fixture.storage, "/b"), bn::core::StorageStatus::kOk);
  EXPECT_EQ(fixture.Label(count - 1), entries[count - 1].label);
}

TEST(ContentsIndex, ReadsTheEntriesAroundOneThatTheCardFailedToReadAsTheyAre) {
  // The table spans several of the file's blocks. After the last entry, the
  // read of an entry near the start needs storage, which fails.
  const std::vector<BookContentsEntry> entries = Many(1000);
  Fixture fixture(entries);
  fixture.Build();
  constexpr std::size_t kApart = ContentsIndex::MostEntriesFor(1000);
  EXPECT_EQ(fixture.Label(999), entries[999].label);
  fixture.storage.failReads = true;
  EXPECT_EQ(fixture.index.Read(kApart), std::unexpected(BundleStatus::kStoreFailed));
  fixture.storage.failReads = false;
  ASSERT_EQ(fixture.file.Reopen(fixture.storage, "/b"), bn::core::StorageStatus::kOk);
  for (const std::size_t which : {kApart - 1, kApart, std::size_t{999}}) {
    EXPECT_EQ(fixture.Label(which), entries[which].label) << which;
  }
}

TEST(ContentsIndex, HasNothingBeforeItIsCompleteAndAfterItForgets) {
  Fixture fixture(Many(40));
  EXPECT_EQ(fixture.index.Read(0), std::unexpected(BundleStatus::kMisused));
  fixture.index.Begin(fixture.bundle, 0);
  ASSERT_TRUE(fixture.index.Step());
  EXPECT_TRUE(fixture.index.Reading());
  EXPECT_EQ(fixture.index.Count(), 0U);
  EXPECT_EQ(fixture.index.Read(0), std::unexpected(BundleStatus::kMisused));
  while (fixture.index.Step()) {
  }
  EXPECT_EQ(fixture.index.Count(), 40U);
  fixture.index.Forget();
  EXPECT_EQ(fixture.index.Count(), 0U);
  EXPECT_EQ(fixture.index.Read(0), std::unexpected(BundleStatus::kMisused));
  // The index does not read a bundle that is not open.
  fixture.bundle.Close();
  fixture.index.Begin(fixture.bundle, 0);
  EXPECT_FALSE(fixture.index.Step());
  EXPECT_EQ(fixture.index.Status(), BundleStatus::kMisused);
}

}  // namespace
