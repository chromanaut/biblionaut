#include "reader/menu_contents.h"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "bundle_builder.h"
#include "core/block_file.h"
#include "core/storage.h"
#include "core/trace_stream.h"
#include "epub/book_bundle.h"
#include "epub/bundle.h"
#include "epub/contents_index.h"
#include "storage_fakes.h"
#include "stream_fakes.h"
#include "trace_fakes.h"

namespace {

using bn::epub::kBundleNoChapter;
using bn::reader::MenuContents;
using bn::test::BookContentsEntry;

constexpr std::size_t kChapters = 8;

// The contents of a book of eight chapters with nothing in them, as the menu
// reads them.
struct Fixture {
  explicit Fixture(const std::vector<BookContentsEntry>& entries) {
    EXPECT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
    EXPECT_TRUE(bn::test::WriteBundle(storage, "/b", std::vector<bn::test::BookChapter>(kChapters), 700, {}, {}, {},
                                      {.title = "", .contents = entries}));
    EXPECT_EQ(file.Open(storage, "/b", bn::core::OpenMode::kRead), bn::core::StorageStatus::kOk);
    EXPECT_EQ(bundle.Open(file), bn::epub::BundleStatus::kOk);
  }
  // Reads all the entries.
  void Read(std::size_t chapter = 0) {
    contents.Begin(bundle, chapter);
    contents.ReadUntil(UINT64_MAX);
    EXPECT_FALSE(contents.Reading());
  }
  // Where the entry at `index` leads: the entry that begins there, its chapter
  // and its id.
  std::string Find(std::size_t index) {
    const std::optional<MenuContents::Destination> found = contents.Find(index);
    return found ? std::to_string(found->entry) + ": " + std::to_string(found->chapter) + "#" + found->id : "nowhere";
  }
  // The lines logged since the last call.
  std::vector<std::string> Lines() {
    std::vector<std::string> lines;
    for (const bn::test::StreamItem& item : bn::test::ParseStream(sink.received)) {
      lines.push_back(item.Text());
    }
    sink.received.clear();
    return lines;
  }

  bn::test::FakeStorage storage;
  alignas(4) std::array<std::uint8_t, 4096> fileBuffer{};
  bn::core::BlockFile file{fileBuffer};
  alignas(4) std::array<std::uint8_t, bn::epub::kBundlePageBytes> page{};
  bn::epub::Bundle bundle{page};
  bn::test::TraceFixture<16> trace;
  bn::test::FakeSink sink;
  bn::core::TraceStream stream{trace.tracer, sink};
  bn::test::FakeClock clock;
  MenuContents contents{clock, stream};
};

using Lines = std::vector<std::string>;

// A heading that leads to no chapter, over `under` entries that lead to none
// either and then one that leads to the third chapter.
std::vector<BookContentsEntry> HeadingOver(std::size_t under) {
  std::vector<BookContentsEntry> entries(under + 1, {.depth = 1, .document = kBundleNoChapter, .id = "", .label = ""});
  entries.front().depth = 0;
  entries.push_back({.depth = 1, .document = 2, .id = "", .label = ""});
  return entries;
}

// So many entries that their table spans several of the file's blocks, each
// with an id of its own.
std::vector<BookContentsEntry> Many() {
  std::vector<BookContentsEntry> entries;
  entries.reserve(1000);
  for (std::size_t i = 0; i < 1000; ++i) {
    entries.push_back({.depth = 1, .document = 1, .id = "p" + std::to_string(i), .label = "entry"});
  }
  return entries;
}

TEST(MenuContents, HasTheLabelAndTheDepthOfEachEntry) {
  const std::string tooLong(MenuContents::kMostLabelBytes + 1, 'a');
  Fixture fixture({{.depth = 0, .document = 0, .id = "", .label = "one"},
                   {.depth = 2, .document = 1, .id = "part", .label = "two"},
                   {.depth = 1, .document = 1, .id = "", .label = tooLong}});
  fixture.Read(1);
  ASSERT_EQ(fixture.contents.Count(), 3U);
  EXPECT_EQ(fixture.contents.Nearest(), 1U);
  EXPECT_EQ(fixture.contents.Label(0), "one");
  EXPECT_EQ(fixture.contents.Depth(0), 0U);
  EXPECT_EQ(fixture.contents.Label(1), "two");
  EXPECT_EQ(fixture.contents.Depth(1), 2U);
  EXPECT_EQ(fixture.contents.Label(2), tooLong.substr(1));
  // There is no fourth.
  EXPECT_EQ(fixture.contents.Label(3), "");
  EXPECT_EQ(fixture.contents.Depth(3), 0U);
  EXPECT_EQ(fixture.Lines(), Lines{});
}

TEST(MenuContents, FindsTheChapterAndTheIdThatAnEntryLeadsTo) {
  const std::string longest(UINT8_MAX, 'i');
  Fixture fixture({{.depth = 0, .document = 0, .id = "", .label = "one"},
                   {.depth = 0, .document = kChapters - 1, .id = longest, .label = "two"}});
  fixture.Read();
  EXPECT_EQ(fixture.Find(0), "0: 0#");
  EXPECT_EQ(fixture.Find(1), "1: 7#" + longest);
  EXPECT_EQ(fixture.Lines(),
            (Lines{"book: entry 1 of the contents: chapter 1", "book: entry 2 of the contents: chapter 8, at an id"}));
}

TEST(MenuContents, FindsTheFirstEntryUnderAHeadingThatLeadsToAChapter) {
  Fixture fixture({{.depth = 0, .document = kBundleNoChapter, .id = "", .label = "a book"},
                   {.depth = 1, .document = kBundleNoChapter, .id = "", .label = "a part"},
                   {.depth = 2, .document = 3, .id = "x", .label = "a chapter"},
                   {.depth = 1, .document = kBundleNoChapter, .id = "", .label = "a part of nothing"},
                   {.depth = 1, .document = 4, .id = "", .label = "beside it"},
                   {.depth = 0, .document = kBundleNoChapter, .id = "", .label = "the end"}});
  fixture.Read();
  EXPECT_EQ(fixture.Find(0), "2: 3#x");
  EXPECT_EQ(fixture.Find(1), "2: 3#x");
  // The entries after these two are not under them.
  EXPECT_EQ(fixture.Find(3), "nowhere");
  EXPECT_EQ(fixture.Find(5), "nowhere");
  // Each line names the entry chosen.
  EXPECT_EQ(fixture.Lines(), (Lines{"book: entry 1 of the contents: chapter 4, at an id",
                                    "book: entry 2 of the contents: chapter 4, at an id",
                                    "book: entry 4 of the contents: it leads to no chapter",
                                    "book: entry 6 of the contents: it leads to no chapter"}));
}

TEST(MenuContents, LooksAtNoMoreEntriesUnderAHeadingThanItStates) {
  Fixture near(HeadingOver(MenuContents::kMostUnderHeading - 1));
  near.Read();
  EXPECT_EQ(near.Find(0), std::to_string(MenuContents::kMostUnderHeading) + ": 2#");
  Fixture far(HeadingOver(MenuContents::kMostUnderHeading));
  far.Read();
  EXPECT_EQ(far.Find(0), "nowhere");
}

TEST(MenuContents, FindsNoPlaceWhereTheCardFailsToReadTheEntryOrOneUnderIt) {
  // The first entry that begins past the file's first block of the table.
  std::vector<BookContentsEntry> entries = Many();
  std::size_t past = 0;
  {
    Fixture fixture(entries);
    fixture.Read();
    ASSERT_EQ(fixture.contents.Depth(0), 1U);
    fixture.storage.failReads = true;
    while (past < entries.size() && fixture.contents.Depth(past) == 1) {
      ++past;
    }
  }
  ASSERT_GT(past, 1U);
  ASSERT_LT(past, entries.size());
  // The entry before it is a heading that leads to no chapter. It has no id,
  // which the card would fail to read too, and is as long as it was.
  BookContentsEntry& heading = entries[past - 1];
  heading.depth = 0;
  heading.document = kBundleNoChapter;
  heading.label += heading.id;
  heading.id.clear();
  Fixture fixture(entries);
  fixture.Read();
  ASSERT_EQ(fixture.Find(0), "0: 1#p0");
  static_cast<void>(fixture.Lines());
  fixture.storage.failReads = true;
  EXPECT_EQ(fixture.Find(past - 1), "nowhere");
  EXPECT_EQ(fixture.Find(past), "nowhere");
  const auto failed = [](std::size_t index) {
    return "book: entry " + std::to_string(index + 1) + " of the contents: the viewer could not read it (store failed)";
  };
  EXPECT_EQ(fixture.Lines(), (Lines{failed(past - 1), failed(past)}));
  // Once the file is open again, the heading leads to the entry under it.
  fixture.storage.failReads = false;
  ASSERT_EQ(fixture.file.Reopen(fixture.storage, "/b"), bn::core::StorageStatus::kOk);
  EXPECT_EQ(fixture.Find(past - 1), std::to_string(past) + ": 1#p" + std::to_string(past));
}

TEST(MenuContents, HasTheNumberOfEntriesInTheBundleWhileItReads) {
  Fixture fixture(Many());
  EXPECT_FALSE(fixture.contents.Reading());
  EXPECT_EQ(fixture.contents.Count(), 0U);
  fixture.contents.Begin(fixture.bundle, 0);
  EXPECT_TRUE(fixture.contents.Reading());
  EXPECT_EQ(fixture.contents.Count(), 1000U);
  // It reads one step each time where the time is already up.
  std::size_t calls = 0;
  while (fixture.contents.Reading() && calls < 1000) {
    EXPECT_EQ(fixture.contents.Count(), 1000U);
    EXPECT_EQ(fixture.contents.Label(0), "");
    fixture.contents.ReadUntil(0);
    ++calls;
  }
  EXPECT_EQ(calls, (1000 / bn::epub::ContentsIndex::kEntriesPerStep) + 1);
  EXPECT_EQ(fixture.contents.Count(), 1000U);
  EXPECT_EQ(fixture.contents.Label(0), "entry");
  // Then there is nothing more to read, and nothing to log.
  fixture.contents.ReadUntil(UINT64_MAX);
  EXPECT_EQ(fixture.Lines(), Lines{});
  fixture.contents.Forget();
  EXPECT_EQ(fixture.contents.Count(), 0U);
  EXPECT_EQ(fixture.contents.Label(0), "");
}

TEST(MenuContents, HasTheEntriesBeforeAFailedReadAndLogsWhy) {
  Fixture fixture(Many());
  fixture.contents.Begin(fixture.bundle, 0);
  fixture.contents.ReadUntil(0);
  fixture.storage.failReads = true;
  fixture.contents.ReadUntil(UINT64_MAX);
  EXPECT_FALSE(fixture.contents.Reading());
  const std::size_t count = fixture.contents.Count();
  EXPECT_GE(count, bn::epub::ContentsIndex::kEntriesPerStep);
  EXPECT_LT(count, 1000U);
  EXPECT_EQ(fixture.Lines(), Lines{"book: the menu has " + std::to_string(count) +
                                   " of the 1000 entries of the contents (store failed)"});
}

}  // namespace
