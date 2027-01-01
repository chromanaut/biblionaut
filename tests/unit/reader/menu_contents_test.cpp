#include "books/menu_contents.h"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "bundle_builder.h"
#include "core/block_file.h"
#include "core/input.h"
#include "core/storage.h"
#include "core/trace_stream.h"
#include "epub/book_bundle.h"
#include "epub/bundle.h"
#include "epub/contents_index.h"
#include "input_fakes.h"
#include "storage_fakes.h"
#include "stream_fakes.h"
#include "trace_fakes.h"

namespace {

using bn::epub::kBundleNoChapter;
using bn::reader::MenuContents;
using bn::test::BookContentsEntry;

constexpr std::size_t kChapters = 8;

// A book of empty chapters with the given contents.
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
    contents.ReadUntil({clock, UINT64_MAX});
    EXPECT_FALSE(contents.Reading());
  }
  // Returns the result of Find() as "entry: chapter#id".
  std::string Find(std::size_t index) {
    const std::optional<MenuContents::Destination> found = contents.Find(index);
    return found ? std::to_string(found->entry) + ": " + std::to_string(found->chapter) + "#" + found->id : "nowhere";
  }
  // Returns the lines logged since the last call.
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
  MenuContents contents{stream};
};

using Lines = std::vector<std::string>;

// Makes a heading, `under` entries below it that point to no chapter either,
// and then an entry that points to the third chapter.
std::vector<BookContentsEntry> HeadingOver(std::size_t under) {
  std::vector<BookContentsEntry> entries(under + 1, {.depth = 1, .document = kBundleNoChapter, .id = "", .label = ""});
  entries.front().depth = 0;
  entries.push_back({.depth = 1, .document = 2, .id = "", .label = ""});
  return entries;
}

// Makes so many entries that their table spans several blocks of the file. Each
// has a different id.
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
  // There is no fourth entry.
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
  // Each line names the chosen entry, not the entry under it.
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
  // Finds the first entry that is not in the block of the file that holds the
  // start of the table, so that reading it needs the card.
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
  // Makes the previous entry a heading without a chapter. It has no id, because
  // the card would fail that read too. Its length does not change, so that the
  // next entry stays in its block.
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
  // Each call does one step, although its time has passed.
  std::size_t calls = 0;
  while (fixture.contents.Reading() && calls < 1000) {
    EXPECT_EQ(fixture.contents.Count(), 1000U);
    EXPECT_EQ(fixture.contents.Label(0), "");
    fixture.contents.ReadUntil({fixture.clock, 0});
    ++calls;
  }
  EXPECT_EQ(calls, (1000 / bn::epub::ContentsIndex::kEntriesPerStep) + 1);
  EXPECT_EQ(fixture.contents.Count(), 1000U);
  EXPECT_EQ(fixture.contents.Label(0), "entry");
  // Nothing is left to read or to log.
  fixture.contents.ReadUntil({fixture.clock, UINT64_MAX});
  EXPECT_EQ(fixture.Lines(), Lines{});
  fixture.contents.Forget();
  EXPECT_EQ(fixture.contents.Count(), 0U);
  EXPECT_EQ(fixture.contents.Label(0), "");
}

TEST(MenuContents, YieldsBetweenIndexStepsWithoutTakingThePress) {
  Fixture fixture(Many());
  bn::test::FakeInput input;
  input.Press(bn::core::Button::kBack, 0);
  fixture.contents.Begin(fixture.bundle, 0);
  fixture.contents.ReadUntil({fixture.clock, UINT64_MAX, &input});
  EXPECT_TRUE(fixture.contents.Reading());
  bn::core::InputEvent event{};
  ASSERT_TRUE(input.Next(event));
  fixture.contents.ReadUntil({fixture.clock, UINT64_MAX, &input});
  EXPECT_FALSE(fixture.contents.Reading());
  EXPECT_EQ(fixture.contents.Label(0), "entry");
}

TEST(MenuContents, HasTheEntriesBeforeAFailedReadAndLogsWhy) {
  Fixture fixture(Many());
  fixture.contents.Begin(fixture.bundle, 0);
  fixture.contents.ReadUntil({fixture.clock, 0});
  fixture.storage.failReads = true;
  fixture.contents.ReadUntil({fixture.clock, UINT64_MAX});
  EXPECT_FALSE(fixture.contents.Reading());
  const std::size_t count = fixture.contents.Count();
  EXPECT_GE(count, bn::epub::ContentsIndex::kEntriesPerStep);
  EXPECT_LT(count, 1000U);
  EXPECT_EQ(fixture.Lines(), Lines{"book: the menu has " + std::to_string(count) +
                                   " of the 1000 entries of the contents (store failed)"});
}

}  // namespace
