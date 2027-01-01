#include "epub/zip.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <random>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/block_file.h"
#include "core/checksum.h"
#include "core/inflate.h"
#include "counters.h"
#include "storage_fakes.h"
#include "zip_builder.h"

namespace {

using bn::core::BlockFile;
using bn::core::ByteSource;
using bn::core::OpenMode;
using bn::core::StorageStatus;
using bn::epub::ZipArchive;
using bn::epub::ZipEntry;
using bn::epub::ZipEntryReader;
using bn::epub::ZipStatus;
using bn::test::CounterNow;
using bn::test::FakeStorage;
using bn::test::Put16;
using bn::test::Put32;
using bn::test::ZipBuilder;
using Bytes = std::vector<std::uint8_t>;
namespace field = bn::test::zip_field;

Bytes BytesOf(std::string_view text) { return {text.begin(), text.end()}; }

// Returns random words, which compress well.
Bytes Text(std::size_t size, std::uint32_t seed) {
  static constexpr std::array<std::string_view, 8> kWords = {"the ",   "page ", "turned ",  "and ",
                                                             "night ", "fell ", "quietly ", "\n"};
  std::mt19937 random(seed);
  Bytes bytes;
  bytes.reserve(size + 16);
  while (bytes.size() < size) {
    const std::string_view word = kWords[random() % kWords.size()];
    bytes.insert(bytes.end(), word.begin(), word.end());
  }
  bytes.resize(size);
  return bytes;
}

// Returns bytes that do not compress at all.
Bytes Noise(std::size_t size, std::uint32_t seed) {
  std::mt19937 random(seed);
  Bytes bytes(size);
  for (std::uint8_t& byte : bytes) {
    byte = static_cast<std::uint8_t>(random());
  }
  return bytes;
}

// The window of every ZipEntryReader in these tests. The tests do not clear it,
// so a reader that returns bytes that it did not inflate fails a test.
Bytes& Window() {
  static Bytes window(bn::core::Inflater::kWindowBytes);
  return window;
}

// A ZIP file on a started storage, open through a buffer of `blockBytes`, with
// a ZipArchive and a ZipEntryReader.
struct ZipFixture {
  explicit ZipFixture(const Bytes& zip, std::size_t blockBytes = 4096) : buffer(blockBytes), file(buffer) {
    storage.Put("/book.epub", zip);
    EXPECT_EQ(storage.Start(), StorageStatus::kOk);
    EXPECT_EQ(file.Open(storage, "/book.epub", OpenMode::kRead), StorageStatus::kOk);
  }

  struct Result {
    Bytes out;                          // The bytes that ZipEntryReader returned.
    ZipStatus status = ZipStatus::kOk;  // The reader's status at the end.
    bool finished = false;              // Whether the reader reached the end, and found the entry sound.
  };

  // Reads `entry` in pieces of `piece` bytes, until it ends or fails.
  Result ReadAll(const ZipEntry& entry, std::size_t piece = 1000) {
    Result result;
    result.status = reader.Open(file, entry);
    if (result.status != ZipStatus::kOk) {
      return result;
    }
    Bytes part(piece);
    for (;;) {
      const std::ptrdiff_t read = reader.Read(part);
      if (read <= 0) {
        break;
      }
      result.out.insert(result.out.end(), part.begin(), part.begin() + read);
    }
    result.status = reader.Status();
    result.finished = reader.Finished();
    return result;
  }

  // Finds the entry with the name `name`, and reads it.
  Result ReadNamed(std::string_view name, std::size_t piece = 1000) {
    const std::expected<ZipEntry, ZipStatus> entry = archive.Find(name);
    if (!entry) {
      Result result;
      result.status = entry.error();
      return result;
    }
    return ReadAll(*entry, piece);
  }

  FakeStorage storage;
  Bytes buffer;
  BlockFile file;
  ZipArchive archive;
  ZipEntryReader reader{Window()};
};

// A small ZIP file with the files of a book.
struct Sample {
  Sample() {
    builder.Add("mimetype", mimetype);
    builder.Add("META-INF/container.xml", container, {.deflate = true});
    builder.Add("OEBPS/chapter one.xhtml", chapter, {.deflate = true});
    builder.Add("OEBPS/images/cover.jpg", picture);
    zip = builder.Finish();
  }

  static constexpr std::array<std::string_view, 4> kNames = {"mimetype", "META-INF/container.xml",
                                                             "OEBPS/chapter one.xhtml", "OEBPS/images/cover.jpg"};
  Bytes mimetype = BytesOf("application/epub+zip");
  Bytes container = Text(300, 1);
  Bytes chapter = Text(5'000, 2);
  Bytes picture = Noise(3'000, 3);
  ZipBuilder builder;
  Bytes zip;
};

// ---- The directory ----

TEST(ZipArchive, FindsTheDirectoryAndCountsTheEntries) {
  const Sample sample;
  ZipFixture f(sample.zip);
  EXPECT_FALSE(f.archive.IsOpen());
  ASSERT_EQ(f.archive.Open(f.file), ZipStatus::kOk);
  EXPECT_TRUE(f.archive.IsOpen());
  EXPECT_EQ(f.archive.EntryCount(), 4u);

  f.archive.Close();
  EXPECT_FALSE(f.archive.IsOpen());
  EXPECT_EQ(f.archive.EntryCount(), 0u);
  ZipEntry entry;
  EXPECT_EQ(f.archive.Find("mimetype"), std::unexpected(ZipStatus::kNotOpen));
  ZipArchive::Cursor cursor;
  EXPECT_EQ(f.archive.Next(cursor, entry, {}), ZipStatus::kNotOpen);
}

TEST(ZipArchive, ReturnsWhatTheDirectoryRecordsForAnEntry) {
  const Sample sample;
  ZipFixture f(sample.zip);
  ASSERT_EQ(f.archive.Open(f.file), ZipStatus::kOk);

  const std::expected<ZipEntry, ZipStatus> chapter = f.archive.Find("OEBPS/chapter one.xhtml");
  ASSERT_TRUE(chapter.has_value());
  EXPECT_EQ(chapter->method, bn::epub::kZipDeflated);
  EXPECT_EQ(chapter->size, 5'000u);
  EXPECT_EQ(chapter->compressedSize, sample.builder.At(2).dataSize);
  EXPECT_LT(chapter->compressedSize, 2'500u);
  EXPECT_EQ(chapter->headerOffset, sample.builder.At(2).header);
  EXPECT_EQ(chapter->crc32, crc32(0, sample.chapter.data(), static_cast<uInt>(sample.chapter.size())));
  EXPECT_EQ(chapter->nameLength, 23u);
  EXPECT_EQ(chapter->flags, 0u);

  const std::expected<ZipEntry, ZipStatus> mimetype = f.archive.Find("mimetype");
  ASSERT_TRUE(mimetype.has_value());
  EXPECT_EQ(mimetype->method, bn::epub::kZipStored);
  EXPECT_EQ(mimetype->size, 20u);
  EXPECT_EQ(mimetype->compressedSize, 20u);
  EXPECT_EQ(mimetype->headerOffset, 0u);
}

TEST(ZipArchive, MatchesNamesByteForByteButForTheCaseOfAsciiLetters) {
  const std::string longOne = std::string(300, 'x') + "1";
  const std::string longTwo = std::string(300, 'x') + "2";
  // The same word with "é" as one character, and as "e" and a combining accent.
  const std::string composed = "caf\xC3\xA9";
  const std::string decomposed = "cafe\xCC\x81";
  // "Été", which begins with an uppercase letter beyond ASCII.
  const std::string accented = "\xC3\x89t\xC3\xA9";
  const std::vector<std::string> names = {
      "a", "ab", "chapter.xhtml", "text/chapter.xhtml", longOne, longTwo, composed, decomposed, accented, "x[1]"};
  ZipBuilder builder;
  for (const std::string& name : names) {
    builder.Add(name, BytesOf(name));
  }
  ZipFixture f(builder.Finish());
  ASSERT_EQ(f.archive.Open(f.file), ZipStatus::kOk);

  for (const std::string& name : names) {
    const ZipFixture::Result result = f.ReadNamed(name);
    EXPECT_EQ(result.status, ZipStatus::kOk) << name;
    EXPECT_EQ(result.out, BytesOf(name)) << name;
  }
  // A book made on a file system that ignores case can refer to its files this
  // way.
  for (const auto& [asked, name] :
       std::vector<std::pair<std::string, std::string>>{{"A", "a"},
                                                        {"aB", "ab"},
                                                        {"CHAPTER.XHTML", "chapter.xhtml"},
                                                        {"Text/Chapter.xhtml", "text/chapter.xhtml"},
                                                        {std::string(300, 'X') + "2", longTwo},
                                                        {"CAF\xC3\xA9", composed},
                                                        {"\xC3\x89T\xC3\xA9", accented}}) {
    const ZipFixture::Result result = f.ReadNamed(asked);
    EXPECT_EQ(result.status, ZipStatus::kOk) << asked.substr(0, 40);
    EXPECT_EQ(result.out, BytesOf(name)) << asked.substr(0, 40);
  }
  // These match no entry. A letter beyond ASCII must be in the same case. The
  // codes of '[' and '{' differ by 32, as those of 'A' and 'a' do, but they are
  // not letters.
  for (const std::string& name :
       {std::string(), std::string("b"), std::string("chapter.xhtm"), std::string("chapter.xhtml "),
        std::string("/chapter.xhtml"), std::string("text\\chapter.xhtml"), std::string("caf\xC3\x89"),
        std::string("\xC3\xA9t\xC3\xA9"), std::string("x{1}"), std::string("X{1}"), std::string(300, 'x') + "3",
        std::string(300, 'x'), std::string(70'000, 'x')}) {
    EXPECT_EQ(f.archive.Find(name), std::unexpected(ZipStatus::kNotFound)) << name.substr(0, 40);
  }
}

TEST(ZipArchive, FindsEitherOfTwoNamesThatDifferOnlyInCase) {
  // The EPUB standard forbids such names. The entry that a search finds depends
  // on where the search starts.
  ZipBuilder builder;
  builder.Add("Chapter.xhtml", BytesOf("first"));
  builder.Add("other.xhtml", BytesOf("other"));
  builder.Add("chapter.xhtml", BytesOf("second"));
  ZipFixture f(builder.Finish());
  ASSERT_EQ(f.archive.Open(f.file), ZipStatus::kOk);
  EXPECT_EQ(f.ReadNamed("chapter.xhtml").out, BytesOf("first"));
  EXPECT_EQ(f.ReadNamed("other.xhtml").out, BytesOf("other"));
  EXPECT_EQ(f.ReadNamed("Chapter.xhtml").out, BytesOf("second"));
}

TEST(ZipArchive, GoesThroughTheEntriesInOrder) {
  const Sample sample;
  ZipFixture f(sample.zip);
  ASSERT_EQ(f.archive.Open(f.file), ZipStatus::kOk);

  ZipArchive::Cursor cursor;
  std::array<char, 64> name{};
  ZipEntry entry;
  for (const std::string_view expected : Sample::kNames) {
    ASSERT_EQ(f.archive.Next(cursor, entry, name), ZipStatus::kOk) << expected;
    EXPECT_EQ(std::string_view(name.data(), entry.nameLength), expected);
  }
  EXPECT_EQ(entry.size, 3'000u) << "the last entry's size";
  EXPECT_EQ(f.archive.Next(cursor, entry, name), ZipStatus::kEnd);
  EXPECT_EQ(f.archive.Next(cursor, entry, name), ZipStatus::kEnd);

  ZipArchive::Cursor again;
  ASSERT_EQ(f.archive.Next(again, entry, name), ZipStatus::kOk);
  ASSERT_EQ(f.archive.Next(again, entry, name), ZipStatus::kOk);
  const std::expected<ZipEntry, ZipStatus> found = f.archive.Find("META-INF/container.xml");
  ASSERT_TRUE(found.has_value());
  EXPECT_EQ(found->headerOffset, entry.headerOffset);
  EXPECT_EQ(found->crc32, entry.crc32);
  EXPECT_EQ(f.ReadAll(entry).out, sample.container);

  // Next() writes as much of the name as fits, and reports its full length.
  ZipArchive::Cursor third;
  std::array<char, 5> small{};
  ASSERT_EQ(f.archive.Next(third, entry, small), ZipStatus::kOk);
  EXPECT_EQ(std::string_view(small.data(), small.size()), "mimet");
  EXPECT_EQ(entry.nameLength, 8u);
  ASSERT_EQ(f.archive.Next(third, entry, {}), ZipStatus::kOk);
  EXPECT_EQ(entry.nameLength, 22u);
}

TEST(ZipArchive, ReadsAnEntryAgainFromWhereItsRecordIs) {
  ZipBuilder builder;
  for (int i = 0; i < 300; ++i) {
    builder.Add("folder/entry-" + std::to_string(i), BytesOf("contents " + std::to_string(i)));
  }
  ZipFixture f(builder.Finish());
  ASSERT_EQ(f.archive.Open(f.file), ZipStatus::kOk);
  std::vector<std::uint32_t> records;
  std::vector<ZipEntry> entries;
  ZipArchive::Cursor cursor;
  ZipEntry entry;
  EXPECT_EQ(f.archive.RecordOffset(cursor), f.archive.DirectoryOffset());
  for (;;) {
    const std::uint32_t record = f.archive.RecordOffset(cursor);
    if (f.archive.Next(cursor, entry, {}) != ZipStatus::kOk) {
      break;
    }
    records.push_back(record);
    entries.push_back(entry);
  }
  ASSERT_EQ(records.size(), 300u);
  // Read the entries in an order far from the directory's.
  for (std::size_t i = 0; i < records.size(); ++i) {
    const std::size_t which = (i * 7) % records.size();
    const std::expected<ZipEntry, ZipStatus> again = f.archive.ReadEntry(records[which]);
    ASSERT_TRUE(again.has_value()) << which;
    EXPECT_EQ(again->headerOffset, entries[which].headerOffset) << which;
    EXPECT_EQ(again->crc32, entries[which].crc32) << which;
    EXPECT_EQ(again->nameLength, entries[which].nameLength) << which;
    EXPECT_EQ(f.ReadAll(*again).out, BytesOf("contents " + std::to_string(which)));
  }
  // No record begins at these positions.
  const std::uint32_t end = f.archive.DirectoryOffset() + f.archive.DirectoryBytes();
  for (const std::uint32_t wrong : {std::uint32_t{0}, records[0] - 1, records[0] + 1, end - 45, end, 0xFFFFFFFFU}) {
    EXPECT_EQ(f.archive.ReadEntry(wrong), std::unexpected(ZipStatus::kDamaged)) << wrong;
  }
  f.archive.Close();
  EXPECT_EQ(f.archive.ReadEntry(records[0]), std::unexpected(ZipStatus::kNotOpen));
}

TEST(ZipArchive, StartsEachSearchWhereTheLastOneEnded) {
  ZipBuilder builder;
  const auto name = [](int number) { return "item" + std::to_string(1000 + number); };
  for (int i = 0; i < 100; ++i) {
    builder.Add(name(i), BytesOf(name(i)));
  }
  ZipFixture f(builder.Finish());
  ASSERT_EQ(f.archive.Open(f.file), ZipStatus::kOk);
  // Returns how many directory records a search for `wanted` reads.
  const auto cost = [&](const std::string& wanted, ZipStatus expected) {
    const std::uint32_t before = CounterNow("zip_records");
    const std::expected<ZipEntry, ZipStatus> found = f.archive.Find(wanted);
    EXPECT_EQ(found ? ZipStatus::kOk : found.error(), expected) << wanted;
    return CounterNow("zip_records") - before;
  };

  // In the directory's order, each search reads one record.
  const std::uint32_t finds = CounterNow("zip_finds");
  for (int i = 0; i < 100; ++i) {
    EXPECT_EQ(cost(name(i), ZipStatus::kOk), 1u) << i;
  }
  EXPECT_EQ(CounterNow("zip_finds") - finds, 100u);
  // After the last entry, the search wraps around to the first.
  EXPECT_EQ(cost(name(0), ZipStatus::kOk), 1u);
  // A search forward reads every entry after the last one found.
  EXPECT_EQ(cost(name(50), ZipStatus::kOk), 50u);
  // A search for the previous entry reads every record except that of the last
  // entry found.
  EXPECT_EQ(cost(name(49), ZipStatus::kOk), 99u);
  // A search for a missing name reads the whole directory, and does not change
  // where the next search starts.
  EXPECT_EQ(cost("nothing", ZipStatus::kNotFound), 100u);
  EXPECT_EQ(cost(name(50), ZipStatus::kOk), 1u);
  // The entry just found is the last one that the search reads.
  EXPECT_EQ(cost(name(50), ZipStatus::kOk), 100u);
}

TEST(ZipArchive, ExaminesABoundedPartOfTheDirectoryInEachStepOfASearch) {
  ZipBuilder builder;
  const auto name = [](int number) { return "OEBPS/text/chapter-" + std::to_string(10'000 + number) + ".xhtml"; };
  for (int i = 0; i < 5'000; ++i) {
    builder.Add(name(i), BytesOf("x"));
  }
  ZipFixture f(builder.Finish());
  ASSERT_EQ(f.archive.Open(f.file), ZipStatus::kOk);
  // Start after an entry in the middle, so that the search wraps around.
  ASSERT_TRUE(f.archive.Find(name(3'000)).has_value());
  ZipEntry entry;

  // Searches for `wanted` in steps, and checks each step against its bound.
  // Returns the number of steps.
  const auto search = [&](const std::string& wanted, ZipStatus expected) {
    ZipArchive::Search state;
    std::uint32_t steps = 0;
    for (;;) {
      const std::uint32_t recordsBefore = CounterNow("zip_records");
      const std::size_t readsBefore = f.storage.reads.size();
      const ZipStatus status = f.archive.FindStep(wanted, state, entry);
      ++steps;
      EXPECT_LE(CounterNow("zip_records") - recordsBefore, ZipArchive::kRecordsPerFindStep)
          << wanted << " step " << steps;
      EXPECT_LE(f.storage.reads.size() - readsBefore, 2u) << wanted << " step " << steps;
      if (status != ZipStatus::kMore) {
        EXPECT_EQ(status, expected) << wanted;
        return steps;
      }
      if (steps > 10'000) {
        ADD_FAILURE() << "the search for " << wanted << " did not end";
        return steps;
      }
    }
  };

  // This name is as long as every entry's name, so the search compares it with
  // each of them.
  const std::string missing = "OEBPS/text/chapter-99999.xhtml";
  ASSERT_EQ(missing.size(), name(0).size());
  const std::uint32_t finds = CounterNow("zip_finds");
  const std::uint32_t records = CounterNow("zip_records");
  const std::uint32_t taken = search(missing, ZipStatus::kNotFound);
  EXPECT_GE(taken, 5'000 / ZipArchive::kRecordsPerFindStep);
  EXPECT_EQ(CounterNow("zip_records") - records, 5'000u) << "every record once";
  EXPECT_EQ(CounterNow("zip_finds") - finds, 1u) << "one search, however many steps";

  // A search for the entry before the last one found examines 4,999 records. A
  // search in steps finds the same entry as Find(), and also sets where the next
  // search starts.
  EXPECT_GE(search(name(2'999), ZipStatus::kOk), 4'999 / ZipArchive::kRecordsPerFindStep);
  const std::uint32_t found = entry.headerOffset;
  const std::expected<ZipEntry, ZipStatus> whole = f.archive.Find(name(2'999));
  ASSERT_TRUE(whole.has_value());
  EXPECT_EQ(found, whole->headerOffset);
  EXPECT_EQ(search(name(3'000), ZipStatus::kOk), 1u);
}

TEST(ZipArchive, YieldsBeforeTheNextHeaderOrNameWouldCrossABlock) {
  const std::string wanted = "book.css";
  // The second record starts on the boundary, straddles it in the header
  // or the name, or fits exactly. A comment keeps the end record far away.
  for (const std::size_t left : {0U, 1U, 46U, 53U, 54U}) {
    SCOPED_TRACE(left);
    ZipBuilder builder;
    builder.Add("a", {}).Add(wanted, {}, {.comment = std::string(4096, 'c')});
    const std::size_t firstRecordBytes = field::kRecordName + 1;
    builder.Loose(Bytes(4096 - left - firstRecordBytes - builder.At(1).data));
    ZipFixture f(builder.Finish());
    ASSERT_EQ(builder.At(1).record, 4096 - left);
    ASSERT_EQ(f.archive.Open(f.file), ZipStatus::kOk);
    f.storage.reads.clear();
    ZipArchive::Search search;
    ZipEntry entry;
    ZipStatus status = f.archive.FindStep(wanted, search, entry);
    ASSERT_EQ(f.storage.reads.size(), 1U);
    EXPECT_EQ(f.storage.reads.front().offset, 0U);
    if (left < field::kRecordName + wanted.size()) {
      ASSERT_EQ(status, ZipStatus::kMore);
      EXPECT_EQ(search.examined, 1U);
      EXPECT_EQ(search.offset, builder.At(1).record);
      status = f.archive.FindStep(wanted, search, entry);
      ASSERT_EQ(f.storage.reads.size(), 2U);
      EXPECT_EQ(f.storage.reads.back().offset, 4096U);
    }
    ASSERT_EQ(status, ZipStatus::kOk);
    EXPECT_EQ(search.examined, 2U);
    EXPECT_EQ(entry.headerOffset, builder.At(1).header);
  }
}

TEST(ZipArchive, ContinuesAWalkOnlyWhileTheNextHeaderAndRequestedNameBytesAreBuffered) {
  // The second record starts in the next block, or the first block
  // holds part of its header, part of its name, or the whole name.
  for (const std::size_t left : {0U, 45U, 46U, 49U, 50U}) {
    SCOPED_TRACE(left);
    ZipBuilder builder;
    builder.Add("a", {}).Add("book", {}, {.comment = std::string(4096, 'c')});
    builder.Loose(Bytes(4096 - left - (field::kRecordName + 1) - builder.At(1).data));
    ZipFixture f(builder.Finish());
    ASSERT_EQ(builder.At(1).record, 4096 - left);
    ASSERT_EQ(f.archive.Open(f.file), ZipStatus::kOk);
    f.storage.reads.clear();
    ZipArchive::Cursor cursor;
    const auto first = cursor;
    ZipEntry entry;
    std::array<char, 512> name{};
    ASSERT_TRUE(f.archive.CanReadInStep(first, cursor, name.size()));
    ASSERT_EQ(f.archive.Next(cursor, entry, name), ZipStatus::kOk);
    EXPECT_EQ(f.archive.EntryIsBuffered(f.archive.RecordOffset(cursor)), left >= field::kRecordName);
    EXPECT_EQ(f.archive.CanReadInStep(first, cursor, 0), left >= field::kRecordName);
    EXPECT_EQ(f.archive.CanReadInStep(first, cursor, 3), left >= field::kRecordName + 3);
    EXPECT_EQ(f.archive.CanReadInStep(first, cursor, name.size()), left >= field::kRecordName + 4);
    EXPECT_EQ(f.storage.reads.size(), 1U);
    ASSERT_TRUE(f.archive.CanReadInStep(cursor, cursor, name.size()));
    ASSERT_EQ(f.archive.Next(cursor, entry, name), ZipStatus::kOk);
    EXPECT_EQ(std::string_view(name.data(), 4), "book");
    EXPECT_EQ(f.storage.reads.size(), left == 50 ? 1U : 2U);
  }
}

TEST(ZipArchive, FinishesASplitFirstRecordBeforeReadingAThirdBlock) {
  // Start both records just before a boundary, less than a block
  // apart so that a limit on distance alone would let both through.
  ZipBuilder builder;
  builder.Add("a", {}, {.comment = std::string(4048, 'c')});
  builder.Add("b", {}, {.comment = std::string(4096, 'c')});
  builder.Loose(Bytes(4095 - builder.At(1).data));
  ZipFixture f(builder.Finish());
  ASSERT_EQ(builder.At(0).record, 4095U);
  ASSERT_EQ(builder.At(1).record, 8190U);
  ASSERT_EQ(f.archive.Open(f.file), ZipStatus::kOk);
  f.storage.reads.clear();
  f.storage.failReadAfter = 2;
  ZipArchive::Search search;
  ZipEntry entry;
  ASSERT_EQ(f.archive.FindStep("b", search, entry), ZipStatus::kMore);
  EXPECT_EQ(search.examined, 1U);
  ASSERT_EQ(f.storage.reads.size(), 2U);
  EXPECT_EQ(f.archive.FindStep("b", search, entry), ZipStatus::kStorageFailed);
  ASSERT_EQ(f.storage.reads.size(), 3U);
  EXPECT_EQ(f.storage.reads.back().offset, 8192U);
}

TEST(ZipArchive, EndsAStepOfASearchAfterFourKilobytesOfLongRecords) {
  // With comments over 1 KB a step examines at most four records.
  ZipBuilder builder;
  const auto name = [](int number) { return "item" + std::to_string(1000 + number); };
  for (int i = 0; i < 200; ++i) {
    builder.Add(name(i), BytesOf("x"), {.comment = std::string(1'100, 'c')});
  }
  ZipFixture f(builder.Finish());
  ASSERT_EQ(f.archive.Open(f.file), ZipStatus::kOk);
  ZipEntry entry;
  ZipArchive::Search state;
  std::uint32_t steps = 0;
  ZipStatus status = ZipStatus::kMore;
  while (status == ZipStatus::kMore && steps < 1'000) {
    const std::uint32_t recordsBefore = CounterNow("zip_records");
    const std::size_t readsBefore = f.storage.reads.size();
    status = f.archive.FindStep("item9999", state, entry);
    ++steps;
    EXPECT_LE(CounterNow("zip_records") - recordsBefore, 4u) << "step " << steps;
    EXPECT_LE(f.storage.reads.size() - readsBefore, 2u) << "step " << steps;
  }
  EXPECT_EQ(status, ZipStatus::kNotFound);
  EXPECT_GE(steps, 50u);
}

TEST(ZipArchive, EndsASearchInStepsAsItEndsAWholeSearch) {
  const Sample sample;
  ZipFixture f(sample.zip);
  ZipEntry entry;
  ZipArchive::Search state;
  EXPECT_EQ(f.archive.FindStep("mimetype", state, entry), ZipStatus::kNotOpen);
  ASSERT_EQ(f.archive.Open(f.file), ZipStatus::kOk);
  state = {};
  EXPECT_EQ(f.archive.FindStep("OEBPS/images/cover.jpg", state, entry), ZipStatus::kOk);
  EXPECT_EQ(f.ReadAll(entry).out, sample.picture);
  state = {};
  EXPECT_EQ(f.archive.FindStep("oebps/IMAGES/cover.jpg", state, entry), ZipStatus::kOk);
  EXPECT_EQ(f.ReadAll(entry).out, sample.picture);
  state = {};
  EXPECT_EQ(f.archive.FindStep("OEBPS/images/cover.jpeg", state, entry), ZipStatus::kNotFound);
  EXPECT_STREQ(bn::epub::ZipStatusName(ZipStatus::kMore), "more");

  // A ZIP file with no entries has nothing to examine.
  ZipFixture empty(ZipBuilder().Finish());
  ASSERT_EQ(empty.archive.Open(empty.file), ZipStatus::kOk);
  state = {};
  EXPECT_EQ(empty.archive.FindStep("mimetype", state, entry), ZipStatus::kNotFound);
}

TEST(ZipArchive, ReadsTheDirectoryOnceToFindEveryEntryInOrder) {
  ZipBuilder builder;
  const auto name = [](int number) { return "OEBPS/text/chapter-" + std::to_string(10'000 + number) + ".xhtml"; };
  for (int i = 0; i < 1'000; ++i) {
    builder.Add(name(i), BytesOf("x"));
  }
  ZipFixture f(builder.Finish());
  const std::size_t directoryBytes = builder.EndRecord() - builder.Directory();
  ASSERT_GT(directoryBytes, 70'000u);

  ASSERT_EQ(f.archive.Open(f.file), ZipStatus::kOk);
  EXPECT_LE(f.storage.reads.size(), 2u) << "to find the directory";
  const std::size_t before = f.storage.reads.size();
  for (int i = 0; i < 1'000; ++i) {
    ASSERT_TRUE(f.archive.Find(name(i)).has_value()) << i;
  }
  EXPECT_LE(f.storage.reads.size() - before, (directoryBytes / 4096) + 2);
}

TEST(ZipArchive, FindsTheEndRecordBehindAComment) {
  const Bytes contents = Text(900, 4);
  for (const std::size_t length : {1U, 21U, 22U, 23U, 255U, 256U, 257U, 4096U, 65534U, 65535U}) {
    ZipBuilder builder;
    builder.Add("only", contents, {.deflate = true});
    ZipFixture f(builder.Finish(Bytes(length, 'c')));
    ASSERT_EQ(f.archive.Open(f.file), ZipStatus::kOk) << length;
    EXPECT_EQ(f.archive.EntryCount(), 1u) << length;
    EXPECT_EQ(f.ReadNamed("only").out, contents) << length;
  }

  // The comment holds the signature of an end record, whose own comment would
  // end after the file does.
  const Bytes comment = {'P', 'K', 5, 6, 0, 0, 0, 0, 1, 0, 1, 0, 9, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF, 'x', 'y', 'z'};
  ZipBuilder builder;
  builder.Add("only", contents);
  ZipFixture withFake(builder.Finish(comment));
  ASSERT_EQ(withFake.archive.Open(withFake.file), ZipStatus::kOk);
  EXPECT_EQ(withFake.ReadNamed("only").out, contents);

  // Bytes after the ZIP file, which its comment length does not include.
  ZipBuilder other;
  other.Add("only", contents);
  Bytes padded = other.Finish();
  padded.resize(padded.size() + 700, 0);
  ZipFixture withMore(padded);
  ASSERT_EQ(withMore.archive.Open(withMore.file), ZipStatus::kOk);
  EXPECT_EQ(withMore.ReadNamed("only").out, contents);
}

TEST(ZipArchive, TakesTheLastRecordWithinTheLegalSearchRange) {
  ZipBuilder builder;
  builder.Add("only", BytesOf("x"));
  // A second, empty directory in the first directory's comment.
  ZipFixture two(builder.Finish(ZipBuilder().Finish(Bytes(512, 'c'))));
  ASSERT_EQ(two.archive.Open(two.file), ZipStatus::kOk);
  EXPECT_EQ(two.archive.EntryCount(), 0U);

  Bytes beyond = ZipBuilder().Finish();
  beyond.resize(beyond.size() + 65'536, 'c');
  ZipFixture outside(beyond);
  EXPECT_EQ(outside.archive.Open(outside.file), ZipStatus::kNotZip);
}

TEST(ZipArchive, FindsTheEndRecordWhereverItFalls) {
  // Open() reads the end of a file with a comment in pieces. Move the end
  // record a byte at a time, so that it crosses the boundary between two pieces
  // at every position.
  for (std::size_t pad = 0; pad < 300; ++pad) {
    ZipBuilder builder;
    builder.Add("pad", Bytes(pad, 'p'));
    ZipFixture f(builder.Finish(BytesOf("c")), 512);
    ASSERT_EQ(f.archive.Open(f.file), ZipStatus::kOk) << pad;
    ASSERT_EQ(f.archive.EntryCount(), 1u) << pad;
  }
}

TEST(ZipArchive, OpensAFileInAtMostNineteenReads) {
  // The last 65,557 bytes can span eighteen blocks. Where the end
  // straddles a block boundary, the first step can read two blocks
  // and the next step can return to the first. Move the end of the
  // file across that boundary a byte at a time.
  for (const bool commented : {false, true}) {
    const Bytes comment(commented ? 65'535 : 0, 'c');
    ZipBuilder plain;
    plain.Add("pad", Bytes());
    const std::size_t shortest = plain.Finish(comment).size();
    std::size_t most = 0;
    for (std::size_t past = 0; past < 24; ++past) {
      const std::size_t pad = 8192 + ((4096 + past - (shortest % 4096)) % 4096);
      ZipBuilder builder;
      builder.Add("pad", Bytes(pad, 'p'));
      const Bytes zip = builder.Finish(comment);
      ASSERT_EQ(zip.size() % 4096, past);
      ZipFixture f(zip);
      const std::size_t before = f.storage.reads.size();
      ZipStatus result = ZipStatus::kMore;
      for (int step = 0; result == ZipStatus::kMore; ++step) {
        ASSERT_LT(step, commented ? 257 : 1);
        EXPECT_FALSE(f.archive.IsOpen());
        const auto reads = f.storage.reads.size();
        result = f.archive.OpenStep(f.file);
        EXPECT_LE(f.storage.reads.size() - reads, 2U);
      }
      ASSERT_EQ(result, ZipStatus::kOk) << past;
      EXPECT_TRUE(f.archive.IsOpen());
      EXPECT_EQ(f.archive.EntryCount(), 1U);
      most = std::max(most, f.storage.reads.size() - before);
    }
    EXPECT_EQ(most, commented ? 19u : 2u);
  }
}

TEST(ZipArchive, AbandonsOrRetriesTheSearchAfterAReadFailure) {
  ZipBuilder builder;
  builder.Add("only", BytesOf("x"));
  ZipFixture f(builder.Finish(Bytes(9000, 'c')));
  ASSERT_EQ(f.archive.OpenStep(f.file), ZipStatus::kMore);
  f.archive.Close();
  ZipFixture second(ZipBuilder().Finish());
  ASSERT_EQ(f.archive.OpenStep(second.file), ZipStatus::kOk);
  f.archive.Close();
  ASSERT_EQ(f.archive.OpenStep(f.file), ZipStatus::kMore);
  f.storage.failReads = true;
  ZipStatus result = ZipStatus::kMore;
  for (int step = 0; result == ZipStatus::kMore && step < 20; ++step) {
    result = f.archive.OpenStep(f.file);
  }
  EXPECT_EQ(result, ZipStatus::kStorageFailed);
  EXPECT_FALSE(f.archive.IsOpen());
  f.storage.failReads = false;
  ASSERT_EQ(f.file.Reopen(f.storage, "/book.epub"), StorageStatus::kOk);
  ASSERT_EQ(f.archive.Open(f.file), ZipStatus::kOk);
  EXPECT_TRUE(f.archive.Find("only").has_value());
}

TEST(ZipArchive, ReadsAFileWithNoEntries) {
  const Bytes zip = ZipBuilder().Finish();
  EXPECT_EQ(zip.size(), 22u);
  ZipFixture f(zip);
  ASSERT_EQ(f.archive.Open(f.file), ZipStatus::kOk);
  EXPECT_EQ(f.archive.EntryCount(), 0u);
  ZipEntry entry;
  EXPECT_EQ(f.archive.Find("mimetype"), std::unexpected(ZipStatus::kNotFound));
  ZipArchive::Cursor cursor;
  EXPECT_EQ(f.archive.Next(cursor, entry, {}), ZipStatus::kEnd);
}

TEST(ZipArchive, RejectsAFileThatIsNotAZipFile) {
  const Sample sample;
  Bytes noSignature = sample.zip;
  noSignature[sample.builder.EndRecord()] = 'Q';
  // The end record lacks its last byte.
  const Bytes cut(sample.zip.begin(), sample.zip.end() - 1);

  for (const Bytes& bytes :
       {Bytes(), Bytes(21, 0), Bytes(22, 0), Text(5'000, 5), Noise(100'000, 6), noSignature, cut}) {
    ZipFixture f(bytes);
    EXPECT_EQ(f.archive.Open(f.file), ZipStatus::kNotZip) << bytes.size();
    EXPECT_FALSE(f.archive.IsOpen());
  }

  Bytes buffer(4096);
  BlockFile closed(buffer);
  ZipArchive archive;
  EXPECT_EQ(archive.Open(closed), ZipStatus::kNotOpen);
}

TEST(ZipArchive, RejectsZip64AndFilesInSeveralParts) {
  const Sample sample;
  const std::size_t end = sample.builder.EndRecord();
  const auto opened = [&](std::size_t at, std::uint32_t value, bool wide) {
    Bytes zip = sample.zip;
    if (wide) {
      Put32(zip, end + at, value);
    } else {
      Put16(zip, end + at, value);
    }
    ZipFixture f(zip);
    return f.archive.Open(f.file);
  };
  // The values that mean that ZIP64 stores the real number elsewhere.
  EXPECT_EQ(opened(field::kEndEntries, 0xFFFF, false), ZipStatus::kUnsupported);
  EXPECT_EQ(opened(field::kEndEntriesHere, 0xFFFF, false), ZipStatus::kUnsupported);
  EXPECT_EQ(opened(field::kEndDirectorySize, 0xFFFFFFFF, true), ZipStatus::kUnsupported);
  EXPECT_EQ(opened(field::kEndDirectoryOffset, 0xFFFFFFFF, true), ZipStatus::kUnsupported);
  // A ZIP64 file has this value in both counts of entries.
  {
    Bytes zip = sample.zip;
    Put16(zip, end + field::kEndEntries, 0xFFFF);
    Put16(zip, end + field::kEndEntriesHere, 0xFFFF);
    ZipFixture f(zip);
    EXPECT_EQ(f.archive.Open(f.file), ZipStatus::kUnsupported);
  }
  // The file is one of several parts.
  EXPECT_EQ(opened(field::kEndDisk, 1, false), ZipStatus::kUnsupported);
  EXPECT_EQ(opened(field::kEndDirectoryDisk, 1, false), ZipStatus::kUnsupported);
  EXPECT_EQ(opened(field::kEndEntriesHere, 3, false), ZipStatus::kUnsupported);
}

TEST(ZipArchive, ReportsAnEntryThatNeedsZip64AndReadsTheOthers) {
  const Sample sample;
  for (const std::size_t at : {field::kRecordSize, field::kRecordCompressedSize, field::kRecordHeaderOffset}) {
    Bytes zip = sample.zip;
    Put32(zip, sample.builder.At(1).record + at, 0xFFFFFFFF);
    ZipFixture f(zip);
    ASSERT_EQ(f.archive.Open(f.file), ZipStatus::kOk);

    ZipEntry entry;
    EXPECT_EQ(f.archive.Find("META-INF/container.xml"), std::unexpected(ZipStatus::kUnsupported));
    EXPECT_EQ(f.ReadNamed("OEBPS/chapter one.xhtml").out, sample.chapter);
    EXPECT_EQ(f.ReadNamed("mimetype").out, sample.mimetype);

    ZipArchive::Cursor cursor;
    std::array<char, 64> name{};
    EXPECT_EQ(f.archive.Next(cursor, entry, name), ZipStatus::kOk);
    EXPECT_EQ(f.archive.Next(cursor, entry, name), ZipStatus::kUnsupported);
    EXPECT_EQ(std::string_view(name.data(), entry.nameLength), "META-INF/container.xml");
    EXPECT_EQ(f.archive.Next(cursor, entry, name), ZipStatus::kOk);
    EXPECT_EQ(std::string_view(name.data(), entry.nameLength), "OEBPS/chapter one.xhtml");
    EXPECT_EQ(f.archive.Next(cursor, entry, name), ZipStatus::kOk);
    EXPECT_EQ(f.archive.Next(cursor, entry, name), ZipStatus::kEnd);
  }
}

TEST(ZipArchive, RejectsADirectoryThatContradictsItself) {
  const Sample sample;
  const std::size_t end = sample.builder.EndRecord();
  const auto directoryBytes = static_cast<std::uint32_t>(end - sample.builder.Directory());
  std::array<char, 64> name{};

  // The directory overlaps the end record.
  {
    Bytes zip = sample.zip;
    Put32(zip, end + field::kEndDirectorySize, directoryBytes + 1);
    ZipFixture f(zip);
    EXPECT_EQ(f.archive.Open(f.file), ZipStatus::kDamaged);
  }
  // The directory starts after the end of the file.
  {
    Bytes zip = sample.zip;
    Put32(zip, end + field::kEndDirectoryOffset, static_cast<std::uint32_t>(zip.size()) + 5);
    ZipFixture f(zip);
    EXPECT_EQ(f.archive.Open(f.file), ZipStatus::kDamaged);
  }
  // The directory is too short for this number of entries.
  {
    Bytes zip = sample.zip;
    Put16(zip, end + field::kEndEntries, 1'000);
    Put16(zip, end + field::kEndEntriesHere, 1'000);
    ZipFixture f(zip);
    EXPECT_EQ(f.archive.Open(f.file), ZipStatus::kDamaged);
  }
  // A record has the wrong signature. ZipArchive still finds the entries before
  // it, and none after it.
  {
    Bytes zip = sample.zip;
    zip[sample.builder.At(2).record] = 'Q';
    ZipFixture f(zip);
    ASSERT_EQ(f.archive.Open(f.file), ZipStatus::kOk);
    EXPECT_TRUE(f.archive.Find("META-INF/container.xml").has_value());
    EXPECT_EQ(f.archive.Find("OEBPS/images/cover.jpg"), std::unexpected(ZipStatus::kDamaged));
    EXPECT_EQ(f.archive.Find("nothing"), std::unexpected(ZipStatus::kDamaged));
    ZipArchive::Cursor cursor;
    ZipEntry entry;
    EXPECT_EQ(f.archive.Next(cursor, entry, name), ZipStatus::kOk);
    EXPECT_EQ(f.archive.Next(cursor, entry, name), ZipStatus::kOk);
    EXPECT_EQ(f.archive.Next(cursor, entry, name), ZipStatus::kDamaged);
    EXPECT_EQ(f.archive.Next(cursor, entry, name), ZipStatus::kDamaged) << "and the cursor does not advance";
  }
  // The name in a record extends past the end of the directory.
  {
    Bytes zip = sample.zip;
    Put16(zip, sample.builder.At(3).record + field::kRecordNameLength, 60'000);
    ZipFixture f(zip);
    ASSERT_EQ(f.archive.Open(f.file), ZipStatus::kOk);
    EXPECT_TRUE(f.archive.Find("OEBPS/chapter one.xhtml").has_value());
    EXPECT_EQ(f.archive.Find("OEBPS/images/cover.jpg"), std::unexpected(ZipStatus::kDamaged));
  }
  // So do the two fields after the name.
  for (const std::size_t at : {field::kRecordExtraLength, field::kRecordCommentLength}) {
    Bytes zip = sample.zip;
    Put16(zip, sample.builder.At(3).record + at, 1);
    ZipFixture f(zip);
    ASSERT_EQ(f.archive.Open(f.file), ZipStatus::kOk);
    EXPECT_EQ(f.archive.Find("OEBPS/images/cover.jpg"), std::unexpected(ZipStatus::kDamaged)) << at;
  }
  // The directory's recorded size makes it end before its last record.
  {
    Bytes zip = sample.zip;
    Put32(zip, end + field::kEndDirectorySize,
          static_cast<std::uint32_t>(sample.builder.At(3).record - sample.builder.Directory()));
    ZipFixture f(zip);
    ASSERT_EQ(f.archive.Open(f.file), ZipStatus::kOk);
    EXPECT_TRUE(f.archive.Find("OEBPS/chapter one.xhtml").has_value());
    EXPECT_EQ(f.archive.Find("OEBPS/images/cover.jpg"), std::unexpected(ZipStatus::kDamaged));
  }
  // The end record states one more entry than the directory has.
  {
    Bytes zip = sample.zip;
    Put16(zip, end + field::kEndEntries, 5);
    Put16(zip, end + field::kEndEntriesHere, 5);
    ZipFixture f(zip);
    ASSERT_EQ(f.archive.Open(f.file), ZipStatus::kOk);
    EXPECT_EQ(f.archive.EntryCount(), 5u);
    EXPECT_EQ(f.ReadNamed("OEBPS/images/cover.jpg").out, sample.picture);
    EXPECT_EQ(f.archive.Find("nothing"), std::unexpected(ZipStatus::kDamaged));
    ZipArchive::Cursor cursor;
    ZipEntry entry;
    for (int i = 0; i < 4; ++i) {
      EXPECT_EQ(f.archive.Next(cursor, entry, name), ZipStatus::kOk) << i;
    }
    EXPECT_EQ(f.archive.Next(cursor, entry, name), ZipStatus::kDamaged);
  }
  // The end record states fewer entries than the directory has. ZipArchive
  // accepts the number.
  {
    Bytes zip = sample.zip;
    Put16(zip, end + field::kEndEntries, 2);
    Put16(zip, end + field::kEndEntriesHere, 2);
    ZipFixture f(zip);
    ASSERT_EQ(f.archive.Open(f.file), ZipStatus::kOk);
    EXPECT_TRUE(f.archive.Find("META-INF/container.xml").has_value());
    EXPECT_EQ(f.archive.Find("OEBPS/chapter one.xhtml"), std::unexpected(ZipStatus::kNotFound));
  }
}

TEST(ZipArchive, ReportsStorageThatFails) {
  const Sample sample;
  // With so small a buffer, nearly every request reads storage.
  {
    ZipFixture f(sample.zip, 64);
    f.storage.failReads = true;
    EXPECT_EQ(f.archive.Open(f.file), ZipStatus::kStorageFailed);
    EXPECT_FALSE(f.archive.IsOpen());
  }
  {
    ZipFixture f(sample.zip, 64);
    ASSERT_EQ(f.archive.Open(f.file), ZipStatus::kOk);
    std::expected<ZipEntry, ZipStatus> entry = f.archive.Find("OEBPS/chapter one.xhtml");
    ASSERT_TRUE(entry.has_value());

    f.storage.failReads = true;
    ZipEntry other;
    EXPECT_EQ(f.archive.Find("mimetype"), std::unexpected(ZipStatus::kStorageFailed));
    ZipArchive::Cursor cursor;
    EXPECT_EQ(f.archive.Next(cursor, other, {}), ZipStatus::kStorageFailed);
    EXPECT_EQ(f.reader.Open(f.file, *entry), ZipStatus::kStorageFailed);
    EXPECT_EQ(f.reader.Status(), ZipStatus::kStorageFailed);

    // Storage also fails while the reader is in the middle of an entry.
    for (const std::string_view name : {"OEBPS/chapter one.xhtml", "OEBPS/images/cover.jpg"}) {
      f.storage.failReads = false;
      ASSERT_EQ(f.file.Reopen(f.storage, "/book.epub"), StorageStatus::kOk);
      entry = f.archive.Find(name);
      ASSERT_TRUE(entry.has_value());
      ASSERT_EQ(f.reader.Open(f.file, *entry), ZipStatus::kOk);
      Bytes part(100);
      ASSERT_EQ(f.reader.Read(part), 100);
      f.storage.failReads = true;
      Bytes rest(5'000);
      std::ptrdiff_t read = f.reader.Read(rest);
      if (read > 0) {
        read = f.reader.Read(rest);  // The first read may return bytes that the reader already had.
      }
      EXPECT_EQ(read, ByteSource::kError) << name;
      EXPECT_EQ(f.reader.Status(), ZipStatus::kStorageFailed) << name;
      EXPECT_FALSE(f.reader.Finished());
    }
  }
}

TEST(ZipArchive, NamesEveryStatus) {
  std::set<std::string> names;
  for (const ZipStatus status : {ZipStatus::kOk, ZipStatus::kEnd, ZipStatus::kNotFound, ZipStatus::kNotOpen,
                                 ZipStatus::kNotZip, ZipStatus::kDamaged, ZipStatus::kBadChecksum,
                                 ZipStatus::kUnsupported, ZipStatus::kStorageFailed, ZipStatus::kNoWindow}) {
    names.insert(bn::epub::ZipStatusName(status));
  }
  EXPECT_EQ(names.size(), 10u);
  EXPECT_FALSE(names.contains("unknown"));
}

// ---- One entry ----

TEST(ZipEntryReader, ReadsStoredAndDeflatedEntries) {
  int read = 0;
  for (const std::size_t size : {0U, 1U, 2U, 4095U, 4096U, 4097U, 40'000U, 100'000U}) {
    for (const bool deflate : {false, true}) {
      for (const bool noise : {false, true}) {
        const Bytes contents = noise ? Noise(size, 7) : Text(size, 8);
        ZipBuilder builder;
        builder.Add("before", Text(700, 9), {.deflate = true});
        builder.Add("it", contents, {.deflate = deflate});
        builder.Add("after", Text(700, 10));
        const Bytes zip = builder.Finish();
        for (const std::size_t blockBytes : {512U, 4096U}) {
          for (const std::size_t piece : {1U, 7U, 1'000U, 4'096U, 200'000U}) {
            if (piece < 1'000 && size > 4'097) {
              continue;  // The test reads only the small entries one byte at a time.
            }
            ZipFixture f(zip, blockBytes);
            ASSERT_EQ(f.archive.Open(f.file), ZipStatus::kOk);
            const ZipFixture::Result result = f.ReadNamed("it", piece);
            const auto what = [&] {
              return std::to_string(size) + " bytes, " + (deflate ? "deflated" : "stored") + ", blocks of " +
                     std::to_string(blockBytes) + ", " + std::to_string(piece) + " at a time";
            };
            ASSERT_EQ(result.status, ZipStatus::kOk) << what();
            ASSERT_TRUE(result.finished) << what();
            ASSERT_TRUE(result.out == contents) << what();
            EXPECT_EQ(f.reader.Remaining(), 0u);
            ++read;
          }
        }
      }
    }
  }
  EXPECT_EQ(read, (6 * 2 * 2 * 2 * 5) + (2 * 2 * 2 * 2 * 3));
}

TEST(ZipEntryReader, ReportsWhatRemainsAndWhenItHasFinished) {
  const Bytes contents = Text(2'500, 11);
  ZipBuilder builder;
  builder.Add("it", contents, {.deflate = true});
  ZipFixture f(builder.Finish());
  ASSERT_EQ(f.archive.Open(f.file), ZipStatus::kOk);
  const std::expected<ZipEntry, ZipStatus> entry = f.archive.Find("it");
  ASSERT_TRUE(entry.has_value());

  Bytes part(1'000);
  EXPECT_EQ(f.reader.Status(), ZipStatus::kNotOpen);
  EXPECT_EQ(f.reader.Read(part), ByteSource::kError);
  EXPECT_FALSE(f.reader.Finished());

  ASSERT_EQ(f.reader.Open(f.file, *entry), ZipStatus::kOk);
  EXPECT_EQ(f.reader.Status(), ZipStatus::kOk);
  EXPECT_EQ(f.reader.Remaining(), 2'500u);
  EXPECT_FALSE(f.reader.Finished());

  EXPECT_EQ(f.reader.Read(part), 1'000);
  EXPECT_EQ(f.reader.Remaining(), 1'500u);
  EXPECT_EQ(f.reader.Read({}), 0) << "a read of no bytes returns 0";
  EXPECT_EQ(f.reader.Remaining(), 1'500u);
  EXPECT_EQ(f.reader.Read(part), 1'000);
  EXPECT_FALSE(f.reader.Finished());

  // With the last bytes, ZipEntryReader also checks the entry.
  EXPECT_EQ(f.reader.Read(part), 500);
  EXPECT_TRUE(f.reader.Finished());
  EXPECT_EQ(f.reader.Status(), ZipStatus::kOk);
  EXPECT_EQ(f.reader.Read(part), 0);
  EXPECT_EQ(f.reader.Read(part), 0);
  EXPECT_TRUE(f.reader.Finished());
}

TEST(ZipEntryReader, ReadsAnEntryWhoseSizesFollowItsData) {
  const Bytes kept = Noise(1'500, 12);
  const Bytes squeezed = Text(9'000, 13);
  ZipBuilder builder;
  builder.Add("kept", kept, {.descriptor = true});
  builder.Add("squeezed", squeezed, {.deflate = true, .descriptor = true});
  builder.Add("last", BytesOf("last"));
  ZipFixture f(builder.Finish());
  ASSERT_EQ(f.archive.Open(f.file), ZipStatus::kOk);
  for (const auto& [name, contents] :
       {std::pair{"kept", kept}, std::pair{"squeezed", squeezed}, std::pair{"last", BytesOf("last")}}) {
    const ZipFixture::Result result = f.ReadNamed(name);
    EXPECT_TRUE(result.finished) << name;
    EXPECT_TRUE(result.out == contents) << name;
  }
}

TEST(ZipEntryReader, SkipsTheExtraFieldInAnEntrysOwnHeader) {
  // The header and the directory record each have an "extra field", and the two
  // can differ. The record can also have a comment.
  const Bytes first = Text(3'000, 14);
  const Bytes second = Noise(800, 15);
  ZipBuilder builder;
  builder.Add("first", first, {.deflate = true, .headerExtra = Noise(37, 16), .recordExtra = Noise(5, 17)});
  builder.Add("second", second, {.headerExtra = Bytes(), .recordExtra = Noise(300, 18), .comment = "a note on it"});
  builder.Add("third", BytesOf("third"), {.headerExtra = Noise(9, 19)});
  ZipFixture f(builder.Finish());
  ASSERT_EQ(f.archive.Open(f.file), ZipStatus::kOk);
  EXPECT_TRUE(f.ReadNamed("third").out == BytesOf("third"));
  EXPECT_TRUE(f.ReadNamed("first").out == first);
  EXPECT_TRUE(f.ReadNamed("second").out == second);
  EXPECT_TRUE(f.reader.Finished());
}

TEST(ZipEntryReader, ChecksTheChecksum) {
  const Bytes contents = Text(6'000, 20);
  for (const bool deflate : {false, true}) {
    ZipBuilder builder;
    builder.Add("it", contents, {.deflate = deflate});
    builder.Add("empty", {});
    Bytes zip = builder.Finish();
    // Change one bit of the recorded checksum.
    zip[builder.At(0).record + field::kRecordCrc] ^= 0x01U;
    // The recorded checksum of this empty entry is not that of empty data.
    Put32(zip, builder.At(1).record + field::kRecordCrc, 0xDEADBEEF);
    ZipFixture f(zip);
    ASSERT_EQ(f.archive.Open(f.file), ZipStatus::kOk);

    const ZipFixture::Result result = f.ReadNamed("it");
    EXPECT_TRUE(result.out == contents) << "ZipEntryReader returns every byte, then reports the bad checksum";
    EXPECT_EQ(result.status, ZipStatus::kBadChecksum);
    EXPECT_FALSE(result.finished);
    Bytes part(10);
    EXPECT_EQ(f.reader.Read(part), ByteSource::kError) << "and later reads fail too";

    const ZipFixture::Result empty = f.ReadNamed("empty");
    EXPECT_TRUE(empty.out.empty());
    EXPECT_EQ(empty.status, ZipStatus::kBadChecksum);
  }

  // Change a byte of a stored entry, which has no inflater to detect it.
  ZipBuilder builder;
  builder.Add("it", contents);
  Bytes zip = builder.Finish();
  zip[builder.At(0).data + 4'000] ^= 0x10U;
  ZipFixture f(zip);
  ASSERT_EQ(f.archive.Open(f.file), ZipStatus::kOk);
  const ZipFixture::Result result = f.ReadNamed("it");
  EXPECT_EQ(result.out.size(), contents.size());
  EXPECT_FALSE(result.out == contents);
  EXPECT_EQ(result.status, ZipStatus::kBadChecksum);
}

TEST(ZipEntryReader, ReturnsNoMoreAndNoLessThanTheDirectoryRecords) {
  const Bytes contents = Text(5'000, 21);
  ZipBuilder builder;
  builder.Add("it", contents, {.deflate = true});
  builder.Add("kept", contents);
  const Bytes good = builder.Finish();
  const std::size_t record = builder.At(0).record;

  // The data is longer than the directory records.
  {
    Bytes zip = good;
    Put32(zip, record + field::kRecordSize, 4'000);
    ZipFixture f(zip);
    ASSERT_EQ(f.archive.Open(f.file), ZipStatus::kOk);
    const ZipFixture::Result result = f.ReadNamed("it");
    EXPECT_TRUE(result.out == Bytes(contents.begin(), contents.begin() + 4'000));
    EXPECT_EQ(result.status, ZipStatus::kDamaged);
    EXPECT_FALSE(result.finished);
  }
  // The data is shorter than the directory records.
  {
    Bytes zip = good;
    Put32(zip, record + field::kRecordSize, 6'000);
    ZipFixture f(zip);
    ASSERT_EQ(f.archive.Open(f.file), ZipStatus::kOk);
    const ZipFixture::Result result = f.ReadNamed("it");
    EXPECT_TRUE(result.out == contents);
    EXPECT_EQ(result.status, ZipStatus::kDamaged);
  }
  // The directory records the entry as empty.
  {
    Bytes zip = good;
    Put32(zip, record + field::kRecordSize, 0);
    ZipFixture f(zip);
    ASSERT_EQ(f.archive.Open(f.file), ZipStatus::kOk);
    const ZipFixture::Result result = f.ReadNamed("it");
    EXPECT_TRUE(result.out.empty());
    EXPECT_EQ(result.status, ZipStatus::kDamaged);
  }
  // The compressed data ends too early.
  {
    Bytes zip = good;
    Put32(zip, record + field::kRecordCompressedSize, static_cast<std::uint32_t>(builder.At(0).dataSize / 2));
    ZipFixture f(zip);
    ASSERT_EQ(f.archive.Open(f.file), ZipStatus::kOk);
    const ZipFixture::Result result = f.ReadNamed("it");
    EXPECT_LT(result.out.size(), contents.size());
    EXPECT_TRUE(std::equal(result.out.begin(), result.out.end(), contents.begin()));
    EXPECT_EQ(result.status, ZipStatus::kDamaged);
  }
  // The two sizes of a stored entry must be equal.
  for (const std::size_t at : {field::kRecordSize, field::kRecordCompressedSize}) {
    Bytes zip = good;
    Put32(zip, builder.At(1).record + at, 4'999);
    ZipFixture f(zip);
    ASSERT_EQ(f.archive.Open(f.file), ZipStatus::kOk);
    const ZipFixture::Result result = f.ReadNamed("kept");
    EXPECT_TRUE(result.out.empty());
    EXPECT_EQ(result.status, ZipStatus::kDamaged) << at;
  }
}

TEST(ZipEntryReader, RejectsEntriesItCannotRead) {
  const Sample sample;
  const std::size_t record = sample.builder.At(2).record;
  const auto read = [&](std::size_t at, std::uint32_t value) {
    Bytes zip = sample.zip;
    Put16(zip, record + at, value);
    ZipFixture f(zip);
    EXPECT_EQ(f.archive.Open(f.file), ZipStatus::kOk);
    ZipFixture::Result result = f.ReadNamed("OEBPS/chapter one.xhtml");
    if (result.status != ZipStatus::kOk) {
      Bytes part(10);
      EXPECT_EQ(f.reader.Read(part), ByteSource::kError);
      EXPECT_EQ(f.reader.Status(), result.status);
    }
    return result;
  };
  // Each of these flags marks an encrypted entry, or an encrypted directory.
  for (const std::uint32_t flags : {0x0001U, 0x0040U, 0x2000U, 0x0041U, 0x0809U}) {
    const ZipFixture::Result result = read(field::kRecordFlags, flags);
    EXPECT_EQ(result.status, ZipStatus::kUnsupported) << flags;
    EXPECT_TRUE(result.out.empty());
  }
  // ZipEntryReader does not support these compression methods.
  for (const std::uint32_t method : {1U, 6U, 9U, 12U, 14U, 93U, 95U, 99U, 0xFFFFU}) {
    EXPECT_EQ(read(field::kRecordMethod, method).status, ZipStatus::kUnsupported) << method;
  }
  // These flags do not prevent reading: UTF-8 names, sizes after the data, and
  // the compressor's effort.
  for (const std::uint32_t flags : {0x0800U, 0x0008U, 0x0002U, 0x0006U, 0x080EU}) {
    const ZipFixture::Result result = read(field::kRecordFlags, flags);
    EXPECT_TRUE(result.finished) << flags;
    EXPECT_TRUE(result.out == sample.chapter) << flags;
  }
}

TEST(ZipEntryReader, NeedsAWindowOnlyForCompressedEntries) {
  const Sample sample;
  ZipFixture f(sample.zip);
  ASSERT_EQ(f.archive.Open(f.file), ZipStatus::kOk);
  const std::expected<ZipEntry, ZipStatus> kept = f.archive.Find("OEBPS/images/cover.jpg");
  ASSERT_TRUE(kept.has_value());
  const std::expected<ZipEntry, ZipStatus> squeezed = f.archive.Find("OEBPS/chapter one.xhtml");
  ASSERT_TRUE(squeezed.has_value());

  Bytes shortWindow(bn::core::Inflater::kWindowBytes - 1);
  ZipEntryReader none({});
  ZipEntryReader tooSmall(shortWindow);
  for (ZipEntryReader* reader : {&none, &tooSmall}) {
    EXPECT_EQ(reader->Open(f.file, *squeezed), ZipStatus::kNoWindow);
    EXPECT_EQ(reader->Status(), ZipStatus::kNoWindow);
    Bytes out(4'000);
    EXPECT_EQ(reader->Read(out), ByteSource::kError);

    ASSERT_EQ(reader->Open(f.file, *kept), ZipStatus::kOk);
    EXPECT_EQ(reader->Read(out), 3'000);
    EXPECT_TRUE(Bytes(out.begin(), out.begin() + 3'000) == sample.picture);
    EXPECT_TRUE(reader->Finished());
  }
}

TEST(ZipEntryReader, RejectsAnEntryThatIsNotWhereTheDirectoryRecordsIt) {
  const Sample sample;
  const auto size = static_cast<std::uint32_t>(sample.zip.size());
  const std::size_t record = sample.builder.At(2).record;
  const std::size_t header = sample.builder.At(2).header;
  const auto status = [&](const Bytes& zip) {
    ZipFixture f(zip);
    EXPECT_EQ(f.archive.Open(f.file), ZipStatus::kOk);
    const ZipFixture::Result result = f.ReadNamed("OEBPS/chapter one.xhtml");
    EXPECT_TRUE(result.out.empty());
    return result.status;
  };
  // The header would start too near the end of the file, after the end, or at
  // the largest offset that is not ZIP64's.
  for (const std::uint32_t offset : {size - 29, size, size + 1'000, 0xFFFFFFFEU}) {
    Bytes zip = sample.zip;
    Put32(zip, record + field::kRecordHeaderOffset, offset);
    EXPECT_EQ(status(zip), ZipStatus::kDamaged) << offset;
  }
  // The offset leads to another kind of record, or to no record.
  {
    Bytes zip = sample.zip;
    Put32(zip, record + field::kRecordHeaderOffset, static_cast<std::uint32_t>(sample.builder.Directory()));
    EXPECT_EQ(status(zip), ZipStatus::kDamaged);
    zip = sample.zip;
    zip[header + field::kHeaderSignature] = 'Q';
    EXPECT_EQ(status(zip), ZipStatus::kDamaged);
  }
  // The header's length would put the data past the end of the file.
  for (const std::size_t at : {field::kHeaderNameLength, field::kHeaderExtraLength}) {
    Bytes zip = sample.zip;
    Put16(zip, header + at, 60'000);
    EXPECT_EQ(status(zip), ZipStatus::kDamaged) << at;
  }
  // The recorded length of the data is longer than the rest of the file.
  {
    Bytes zip = sample.zip;
    Put32(zip, record + field::kRecordCompressedSize, size);
    EXPECT_EQ(status(zip), ZipStatus::kDamaged);
    Put32(zip, record + field::kRecordCompressedSize, 0xFFFFFFFEU);
    EXPECT_EQ(status(zip), ZipStatus::kDamaged);
  }
}

TEST(ZipEntryReader, ReportsCompressedDataThatIsDamaged) {
  // Flip each bit of an entry's compressed data. Either the bytes are still
  // correct, because a few bits are padding, or ZipEntryReader reports the
  // damage.
  const Bytes contents = Text(1'200, 22);
  ZipBuilder builder;
  builder.Add("it", contents, {.deflate = true});
  const Bytes good = builder.Finish();
  const ZipBuilder::Placed& placed = builder.At(0);
  ASSERT_LT(placed.dataSize, 600u);
  int harmless = 0;
  for (std::size_t bit = 0; bit < placed.dataSize * 8; ++bit) {
    Bytes zip = good;
    zip[placed.data + (bit / 8)] = static_cast<std::uint8_t>(zip[placed.data + (bit / 8)] ^ (1U << (bit % 8)));
    ZipFixture f(zip);
    ASSERT_EQ(f.archive.Open(f.file), ZipStatus::kOk);
    const ZipFixture::Result result = f.ReadNamed("it", 500);
    ASSERT_LE(result.out.size(), contents.size()) << "bit " << bit;
    if (result.finished) {
      ASSERT_TRUE(result.out == contents) << "bit " << bit;
      ++harmless;
    } else {
      ASSERT_TRUE(result.status == ZipStatus::kDamaged || result.status == ZipStatus::kBadChecksum)
          << "bit " << bit << ": " << bn::epub::ZipStatusName(result.status);
    }
  }
  EXPECT_LT(harmless, 16);
}

TEST(ZipEntryReader, RejectsAnEntryOfEmptyBlocksAfterReadingLittleOfIt) {
  // Replace the entry's compressed data with a megabyte of empty blocks. The
  // directory does not change, so ZipEntryReader opens the entry. It must
  // reject the entry without reading the whole megabyte.
  ZipBuilder builder;
  builder.Add("before", Text(300, 1), {.deflate = true});
  builder.Add("it", Noise(1U << 20U, 23), {.deflate = true});
  builder.Add("after", Text(300, 2), {.deflate = true});
  Bytes zip = builder.Finish();
  const ZipBuilder::Placed& placed = builder.At(1);
  ASSERT_GT(placed.dataSize, 1'000'000u);
  for (std::size_t at = 0; at + 5 <= placed.dataSize; at += 5) {
    const std::array<std::uint8_t, 5> empty = {0x00, 0x00, 0x00, 0xFF, 0xFF};
    std::ranges::copy(empty, zip.begin() + static_cast<std::ptrdiff_t>(placed.data + at));
  }
  ZipFixture f(zip);
  ASSERT_EQ(f.archive.Open(f.file), ZipStatus::kOk);
  const std::size_t readsBefore = f.storage.reads.size();
  const ZipFixture::Result result = f.ReadNamed("it");
  EXPECT_TRUE(result.out.empty());
  EXPECT_FALSE(result.finished);
  EXPECT_EQ(result.status, ZipStatus::kDamaged) << bn::epub::ZipStatusName(result.status);
  // The entry occupies 257 blocks of the file. Finding and rejecting it reads
  // at most four.
  std::size_t read = 0;
  for (std::size_t i = readsBefore; i < f.storage.reads.size(); ++i) {
    read += f.storage.reads[i].size;
  }
  EXPECT_LE(read, 4u * 4096u);
  EXPECT_TRUE(f.ReadNamed("before").finished);
  EXPECT_TRUE(f.ReadNamed("after").finished);
}

TEST(ZipEntryName, IsReadBackFromTheEntrysOwnHeader) {
  const Sample sample;
  ZipFixture f(sample.zip);
  ASSERT_EQ(f.archive.Open(f.file), ZipStatus::kOk);
  // The name in each entry's own header matches the name in the directory.
  ZipArchive::Cursor cursor;
  std::array<char, 300> listed{};
  std::array<char, 300> name{};
  int entries = 0;
  for (;;) {
    ZipEntry entry;
    if (f.archive.Next(cursor, entry, listed) != ZipStatus::kOk) {
      break;
    }
    const std::expected<std::size_t, ZipStatus> length = bn::epub::ReadZipEntryName(f.file, entry, name);
    ASSERT_TRUE(length.has_value());
    EXPECT_EQ(std::string_view(name.data(), *length), std::string_view(listed.data(), entry.nameLength));
    ++entries;
  }
  EXPECT_EQ(static_cast<std::uint32_t>(entries), f.archive.EntryCount());
  EXPECT_GT(entries, 3);

  // If the name does not fit, ReadZipEntryName() writes its start, and returns
  // its full length.
  const std::expected<ZipEntry, ZipStatus> entry = f.archive.Find("OEBPS/chapter one.xhtml");
  ASSERT_TRUE(entry.has_value());
  std::array<char, 8> small{};
  small.fill('#');
  std::expected<std::size_t, ZipStatus> length = bn::epub::ReadZipEntryName(f.file, *entry, std::span(small).first(5));
  ASSERT_TRUE(length.has_value());
  EXPECT_EQ(*length, 23u);
  EXPECT_EQ(std::string_view(small.data(), 8), "OEBPS###");
  length = bn::epub::ReadZipEntryName(f.file, *entry, std::span<char>());
  ASSERT_TRUE(length.has_value());
  EXPECT_EQ(*length, 23u);
}

TEST(ZipEntryName, IsNotReadFromWhatIsNotAnEntry) {
  const Sample sample;
  const auto size = static_cast<std::uint32_t>(sample.zip.size());
  std::array<char, 300> name{};
  ZipFixture f(sample.zip);
  ASSERT_EQ(f.archive.Open(f.file), ZipStatus::kOk);
  const std::expected<ZipEntry, ZipStatus> entry = f.archive.Find("OEBPS/chapter one.xhtml");
  ASSERT_TRUE(entry.has_value());

  // The offset leaves no room for a header, or leads to no header.
  for (const std::uint32_t offset :
       {size - 29, size, 0xFFFFFFFEU, static_cast<std::uint32_t>(sample.builder.Directory())}) {
    ZipEntry elsewhere = *entry;
    elsewhere.headerOffset = offset;
    EXPECT_EQ(bn::epub::ReadZipEntryName(f.file, elsewhere, name), std::unexpected(ZipStatus::kDamaged)) << offset;
  }
  // The name in the header extends past the end of the file.
  {
    Bytes zip = sample.zip;
    Put16(zip, sample.builder.At(2).header + field::kHeaderNameLength, 0xFFFF);
    ZipFixture damaged(zip);
    EXPECT_EQ(bn::epub::ReadZipEntryName(damaged.file, *entry, name), std::unexpected(ZipStatus::kDamaged));
  }
  // Storage fails, and then the file is closed.
  f.storage.failReads = true;
  f.file.Close();
  ASSERT_EQ(f.file.Open(f.storage, "/book.epub", OpenMode::kRead), StorageStatus::kOk);
  EXPECT_EQ(bn::epub::ReadZipEntryName(f.file, *entry, name), std::unexpected(ZipStatus::kStorageFailed));
  f.file.Close();
  EXPECT_EQ(bn::epub::ReadZipEntryName(f.file, *entry, name), std::unexpected(ZipStatus::kNotOpen));
}

TEST(ZipEntryReader, ReadsOneEntryAfterAnother) {
  const Bytes first = Text(50'000, 23);
  const Bytes second = Text(20'000, 24);
  const Bytes third = Text(8'000, 25);
  const Bytes fourth = Text(45'000, 26);
  ZipBuilder builder;
  builder.Add("first", first, {.deflate = true});
  builder.Add("second", second, {.deflate = true});
  builder.Add("third", third, {.deflate = true});
  builder.Add("fourth", fourth, {.deflate = true});
  builder.Add("fifth", BytesOf("fifth"));
  Bytes zip = builder.Finish();
  zip[builder.At(2).data + 100] ^= 0xFFU;  // Damage the third entry.
  ZipFixture f(zip);
  ASSERT_EQ(f.archive.Open(f.file), ZipStatus::kOk);

  EXPECT_TRUE(f.ReadNamed("first").out == first);

  // Leave an entry before its end.
  const std::expected<ZipEntry, ZipStatus> entry = f.archive.Find("second");
  ASSERT_TRUE(entry.has_value());
  ASSERT_EQ(f.reader.Open(f.file, *entry), ZipStatus::kOk);
  Bytes part(7'000);
  ASSERT_EQ(f.reader.Read(part), 7'000);
  EXPECT_FALSE(f.reader.Finished());

  const ZipFixture::Result broken = f.ReadNamed("third");
  EXPECT_FALSE(broken.finished);
  EXPECT_NE(broken.status, ZipStatus::kOk);

  const ZipFixture::Result last = f.ReadNamed("fourth");
  EXPECT_TRUE(last.finished);
  EXPECT_TRUE(last.out == fourth);
  EXPECT_TRUE(f.ReadNamed("fifth").out == BytesOf("fifth"));
  EXPECT_TRUE(f.ReadNamed("second").out == second);
}

TEST(ZipEntryReader, SharesItsFileWithTheDirectory) {
  const Bytes chapter = Text(30'000, 27);
  ZipBuilder builder;
  builder.Add("first", Text(2'000, 28));
  builder.Add("chapter", chapter, {.deflate = true});
  for (int i = 0; i < 40; ++i) {
    builder.Add("picture" + std::to_string(i), Noise(100, 29));
  }
  const Bytes zip = builder.Finish();

  // Between the pieces of an entry, search and walk the directory through the
  // same BlockFile.
  {
    ZipFixture f(zip, 512);
    ASSERT_EQ(f.archive.Open(f.file), ZipStatus::kOk);
    const std::expected<ZipEntry, ZipStatus> entry = f.archive.Find("chapter");
    ASSERT_TRUE(entry.has_value());
    ASSERT_EQ(f.reader.Open(f.file, *entry), ZipStatus::kOk);
    Bytes out;
    Bytes part(700);
    ZipArchive::Cursor cursor;
    int turn = 0;
    for (;;) {
      const std::ptrdiff_t read = f.reader.Read(part);
      ASSERT_GE(read, 0);
      if (read == 0) {
        break;
      }
      out.insert(out.end(), part.begin(), part.begin() + read);
      ASSERT_TRUE(f.archive.Find("picture" + std::to_string(turn % 40)).has_value());
      ZipEntry other;
      std::array<char, 16> name{};
      (void)f.archive.Next(cursor, other, name);
      ++turn;
    }
    EXPECT_TRUE(out == chapter);
    EXPECT_TRUE(f.reader.Finished());
    EXPECT_GT(turn, 40);
  }
  // Read the entry through a second BlockFile, open on the same file.
  {
    ZipFixture f(zip);
    ASSERT_EQ(f.archive.Open(f.file), ZipStatus::kOk);
    Bytes otherBuffer(4096);
    BlockFile other(otherBuffer);
    ASSERT_EQ(other.Open(f.storage, "/book.epub", OpenMode::kRead), StorageStatus::kOk);
    const std::expected<ZipEntry, ZipStatus> entry = f.archive.Find("chapter");
    ASSERT_TRUE(entry.has_value());
    ASSERT_EQ(f.reader.Open(other, *entry), ZipStatus::kOk);
    Bytes out(40'000);
    EXPECT_EQ(f.reader.Read(out), 30'000);
    out.resize(30'000);
    EXPECT_TRUE(out == chapter);
    EXPECT_TRUE(f.reader.Finished());
  }
}

// ---- Untrusted files ----

// Makes every kind of call on a ZIP file. It requires only that each call
// returns a status, and that no entry returns more bytes than the directory
// records. The sanitizers detect accesses outside the buffers.
void Exercise(const Bytes& zip) {
  ZipFixture f(zip, 512);
  if (f.archive.Open(f.file) != ZipStatus::kOk) {
    return;
  }
  ZipArchive::Cursor cursor;
  std::array<char, 24> name{};
  for (std::uint32_t count = 0; count <= f.archive.EntryCount(); ++count) {
    ZipEntry entry;
    const ZipStatus status = f.archive.Next(cursor, entry, name);
    if (status != ZipStatus::kOk && status != ZipStatus::kUnsupported) {
      break;
    }
    if (status == ZipStatus::kOk) {
      const ZipFixture::Result result = f.ReadAll(entry, 300);
      EXPECT_LE(result.out.size(), entry.size);
      // The search may find the entry, or fail at a damaged record.
      const std::string_view listed(name.data(), std::min<std::size_t>(entry.nameLength, name.size()));
      (void)f.archive.Find(listed).has_value();
    }
  }
  (void)f.archive.Find("no such entry").has_value();
}

// Returns a small ZIP file with several kinds of entry.
Bytes Assorted() {
  ZipBuilder builder;
  builder.Add("mimetype", BytesOf("application/epub+zip"));
  builder.Add("a.xml", Text(300, 30), {.deflate = true});
  builder.Add("b.txt", Text(60, 31), {.descriptor = true});
  builder.Add("c", Text(200, 32), {.deflate = true, .headerExtra = Noise(6, 33), .comment = "c"});
  return builder.Finish(BytesOf("end"));
}

TEST(ZipDirectorySum, ChecksumsTheDirectorysBytesOneBlockPerStep) {
  // A directory of about 18 KB, which begins in the middle of a block.
  ZipBuilder builder;
  for (int i = 0; i < 300; ++i) {
    builder.Add("folder/a-file-with-a-name-of-some-length-" + std::to_string(i) + ".xhtml", Text(40, 1));
  }
  const Bytes zip = builder.Finish();
  const std::size_t end = zip.size() - 22;
  const std::uint32_t bytes =
      std::uint32_t{zip[end + 12]} | (std::uint32_t{zip[end + 13]} << 8U) | (std::uint32_t{zip[end + 14]} << 16U);
  const std::uint32_t offset =
      std::uint32_t{zip[end + 16]} | (std::uint32_t{zip[end + 17]} << 8U) | (std::uint32_t{zip[end + 18]} << 16U);
  ASSERT_GT(bytes, 16'000u);
  ASSERT_NE(offset % 4096, 0u);

  FakeStorage storage;
  storage.Put("/book.zip", zip);
  ASSERT_EQ(storage.Start(), StorageStatus::kOk);
  std::array<std::uint8_t, 4096> buffer{};
  std::array<std::uint8_t, 4096> otherBuffer{};
  alignas(4) std::array<std::uint8_t, 4096> page{};
  BlockFile file(buffer);
  BlockFile other(otherBuffer);
  ASSERT_EQ(file.Open(storage, "/book.zip", OpenMode::kRead), StorageStatus::kOk);
  ASSERT_EQ(other.Open(storage, "/book.zip", OpenMode::kRead), StorageStatus::kOk);
  ZipArchive archive;
  ASSERT_EQ(archive.Open(file), ZipStatus::kOk);
  EXPECT_EQ(archive.DirectoryOffset(), offset);
  EXPECT_EQ(archive.DirectoryBytes(), bytes);

  bn::epub::ZipDirectorySum sum;
  EXPECT_FALSE(sum.Step()) << "nothing to do before Begin()";
  EXPECT_EQ(sum.Status(), ZipStatus::kNotOpen);
  sum.Begin(archive, other, page);
  int steps = 0;
  for (bool more = true; more; ++steps) {
    const std::size_t reads = storage.reads.size();
    more = sum.Step();
    ASSERT_LE(storage.reads.size(), reads + 1) << "a step is one read of storage";
  }
  EXPECT_EQ(sum.Status(), ZipStatus::kOk);
  EXPECT_EQ(sum.Checksum(), bn::core::Crc32(std::span(zip).subspan(offset, bytes)));
  const std::size_t blocks = ((offset + bytes + 4095) / 4096) - (offset / 4096);
  EXPECT_EQ(steps, static_cast<int>(blocks)) << "one step for each block of the file that the directory lies in";

  // One different byte in the directory changes the checksum.
  Bytes changed = zip;
  changed[offset + (bytes / 2)] ^= 0x01U;
  storage.Put("/changed.zip", changed);
  ASSERT_EQ(other.Open(storage, "/changed.zip", OpenMode::kRead), StorageStatus::kOk);
  const std::uint32_t whole = sum.Checksum();
  sum.Begin(archive, other, page);
  while (sum.Step()) {
  }
  EXPECT_EQ(sum.Status(), ZipStatus::kOk);
  EXPECT_NE(sum.Checksum(), whole);

  // Storage fails, the file ends before its directory does, and then `page` is
  // empty or the archive is closed.
  ASSERT_EQ(other.Open(storage, "/book.zip", OpenMode::kRead), StorageStatus::kOk);
  storage.failReads = true;
  sum.Begin(archive, other, page);
  while (sum.Step()) {
  }
  EXPECT_EQ(sum.Status(), ZipStatus::kStorageFailed);
  storage.failReads = false;
  storage.Put("/short.zip", Bytes(zip.begin(), zip.begin() + offset + 100));
  ASSERT_EQ(other.Open(storage, "/short.zip", OpenMode::kRead), StorageStatus::kOk);
  sum.Begin(archive, other, page);
  while (sum.Step()) {
  }
  EXPECT_EQ(sum.Status(), ZipStatus::kStorageFailed);
  sum.Begin(archive, other, std::span<std::uint8_t>{});
  EXPECT_FALSE(sum.Step());
  EXPECT_EQ(sum.Status(), ZipStatus::kNotOpen);
  ZipArchive closed;
  sum.Begin(closed, other, page);
  EXPECT_FALSE(sum.Step());
  EXPECT_EQ(sum.Status(), ZipStatus::kNotOpen);
}

TEST(Zip, SurvivesDamageAnywhereInAFile) {
  const Bytes good = Assorted();
  ASSERT_LT(good.size(), 900u);
  for (std::size_t bit = 0; bit < good.size() * 8; ++bit) {
    Bytes zip = good;
    zip[bit / 8] = static_cast<std::uint8_t>(zip[bit / 8] ^ (1U << (bit % 8)));
    Exercise(zip);
  }
  for (std::size_t length = 0; length < good.size(); ++length) {
    Exercise(Bytes(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(length)));
  }
  // Set every four bytes of the file to numbers that could overflow the
  // arithmetic.
  for (std::size_t at = 0; at + 4 <= good.size(); ++at) {
    for (const std::uint32_t value : {0U, 0x7FFFFFFFU, 0x80000000U, 0xFFFFFFFEU, 0xFFFFFFFFU}) {
      Bytes zip = good;
      Put32(zip, at, value);
      Exercise(zip);
    }
  }
}

TEST(Zip, SurvivesFilesThatWereNeverZipFiles) {
  // Random bytes with enough of a ZIP file's structure for ZipArchive to open
  // them: an end record, and the signature of a record wherever the code
  // expects one.
  // NOLINTNEXTLINE(bugprone-random-generator-seed): the same input in every run, to reproduce a failure.
  std::mt19937 random(2026);
  // Returns a number below `limit`.
  const auto below = [&random](std::size_t limit) { return static_cast<std::uint32_t>(random() % limit); };
  for (int trial = 0; trial < 3'000; ++trial) {
    const std::uint32_t size = 60 + below(600);
    Bytes zip = Noise(size, below(1U << 30U));
    const std::size_t end = zip.size() - 22;
    const std::uint32_t entries = below(6);
    const std::uint32_t directory = below(end);
    const std::uint32_t directorySize = below(end - directory + 1);
    Put32(zip, end, 0x06054B50);
    Put16(zip, end + field::kEndDisk, 0);
    Put16(zip, end + field::kEndDirectoryDisk, 0);
    Put16(zip, end + field::kEndEntriesHere, entries);
    Put16(zip, end + field::kEndEntries, entries);
    Put32(zip, end + field::kEndDirectorySize, directorySize);
    Put32(zip, end + field::kEndDirectoryOffset, directory);
    Put16(zip, end + field::kEndCommentLength, 0);
    if (directory + 46 <= end) {
      Put32(zip, directory, 0x02014B50);
      // Short names, so that ZipArchive also reads a second record.
      Put16(zip, directory + field::kRecordNameLength, below(8));
      Put16(zip, directory + field::kRecordExtraLength, below(8));
      Put16(zip, directory + field::kRecordCommentLength, below(8));
      Put16(zip, directory + field::kRecordMethod, below(2) * 8);
      Put16(zip, directory + field::kRecordFlags, 0);
      const std::uint32_t header = below(end);
      Put32(zip, directory + field::kRecordHeaderOffset, header);
      if (header + 4 <= end) {
        Put32(zip, header, 0x04034B50);
      }
    }
    Exercise(zip);
  }
}

}  // namespace
