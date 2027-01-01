#include "epub/bundle.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "book_paths.h"
#include "core/block_file.h"
#include "core/checksum.h"
#include "core/storage.h"
#include "epub/trace_ids.h"
#include "storage_fakes.h"
#include "trace_fakes.h"

namespace {

using bn::core::BlockFile;
using bn::core::OpenMode;
using bn::core::StorageStatus;
using bn::epub::Bundle;
using bn::epub::BundleBook;
using bn::epub::BundleChapter;
using bn::epub::BundleFile;
using bn::epub::BundleMaker;
using bn::epub::BundleSlotBytes;
using bn::epub::BundleStatus;
using bn::epub::BundleString;
using bn::epub::BundleTable;
using bn::epub::BundleTotals;
using bn::epub::ChapterState;
using bn::test::FakeStorage;
using Bytes = FakeStorage::Bytes;

const char* const kPath = "/book.bundle";

// Read numbers from a file's bytes at the offsets that the format assigns them,
// without any of the code under test.
std::uint32_t U16(const Bytes& bytes, std::size_t at) { return bytes.at(at) | (std::uint32_t{bytes.at(at + 1)} << 8U); }
std::uint32_t U32(const Bytes& bytes, std::size_t at) { return U16(bytes, at) | (U16(bytes, at + 2) << 16U); }
std::uint32_t Crc(const Bytes& bytes, std::size_t from, std::size_t to) {
  return bn::core::Crc32(std::span(bytes).subspan(from, to - from));
}

// Returns part of a file's bytes.
Bytes Part(const Bytes& bytes, std::size_t from, std::size_t count) {
  return {bytes.begin() + static_cast<std::ptrdiff_t>(from), bytes.begin() + static_cast<std::ptrdiff_t>(from + count)};
}

// Bytes that each depend on their position, so that bytes in the wrong place
// show up.
Bytes Pattern(std::size_t count, std::uint32_t seed) {
  Bytes bytes(count);
  for (std::size_t i = 0; i < count; ++i) {
    bytes[i] = static_cast<std::uint8_t>(((i + seed) * 2654435761U) >> 23U);
  }
  return bytes;
}

// The record of the n-th file of a table, with a distinct value in every field.
BundleFile FileNumber(std::uint32_t n, std::uint8_t kind) {
  BundleFile file;
  file.entry.headerOffset = 1000 + (n * 7919);
  file.entry.compressedSize = 300 + n;
  file.entry.size = 900 + (n * 3);
  file.entry.crc32 = 0xC0000000U + n;
  file.entry.method = static_cast<std::uint16_t>(n % 2 == 0 ? 8 : 0);
  file.entry.flags = static_cast<std::uint16_t>(0x0800 + (n % 5));
  file.entry.nameLength = static_cast<std::uint16_t>(20 + (n % 40));
  file.kind = kind;
  file.flags = static_cast<std::uint8_t>(n % 3);
  return file;
}

void ExpectSameFile(const BundleFile& got, const BundleFile& expected, const std::string& what) {
  EXPECT_EQ(got.entry.headerOffset, expected.entry.headerOffset) << what;
  EXPECT_EQ(got.entry.compressedSize, expected.entry.compressedSize) << what;
  EXPECT_EQ(got.entry.size, expected.entry.size) << what;
  EXPECT_EQ(got.entry.crc32, expected.entry.crc32) << what;
  EXPECT_EQ(got.entry.method, expected.entry.method) << what;
  EXPECT_EQ(got.entry.flags, expected.entry.flags) << what;
  EXPECT_EQ(got.entry.nameLength, expected.entry.nameLength) << what;
  EXPECT_EQ(got.kind, expected.kind) << what;
  EXPECT_EQ(got.flags, expected.flags) << what;
}

BundleBook BookOf(std::uint16_t documents, std::uint16_t pictures) {
  BundleBook book;
  book.textRules = 3;
  book.importer = 7;
  book.epubBytes = 1'234'567;
  book.epubModified = 0x5B7A1234;
  book.epubDirectoryChecksum = 0xD1EC7000;
  book.packageChecksum = 0x9AC4A6E0;
  book.documents = documents;
  book.pictures = pictures;
  book.contents = 11;
  book.amiss = 2;
  const std::string madeBy = "tests 1.0";
  std::ranges::copy(madeBy, book.madeBy.begin());
  return book;
}

// Returns a chapter's record for a segment of `bytes` at `offset`. The other
// fields depend on `n` and `bytes`.
BundleChapter ChapterNumber(std::uint32_t n, std::uint32_t offset, std::uint32_t bytes) {
  BundleChapter chapter;
  chapter.state = n % 2 == 0 ? ChapterState::kWhole : ChapterState::kCutShort;
  chapter.reason = static_cast<std::uint8_t>(n % 2 == 0 ? 0 : 5);
  chapter.leftOut = static_cast<std::uint16_t>(n * 3);
  chapter.segmentOffset = offset;
  chapter.segmentBytes = bytes;
  chapter.directoryOffset = bytes - std::min<std::uint32_t>(bytes, 40);
  chapter.directoryBytes = std::min<std::uint32_t>(bytes, 40);
  chapter.directoryChecksum = 0xD0000000U + n;
  chapter.blocks = 10 + n;
  chapter.characters = 1000 + (n * 17);
  for (std::size_t i = 0; i < chapter.classCharacters.size(); ++i) {
    chapter.classCharacters[i] = (n * 100) + static_cast<std::uint32_t>(i);
  }
  for (std::size_t i = 0; i < chapter.characterRows.size(); ++i) {
    chapter.characterRows[i] = static_cast<std::uint8_t>(n + i);
  }
  return chapter;
}

// Storage, the bundle's file, and the memory that a bundle needs.
struct BundleFixture {
  BundleFixture() { EXPECT_EQ(storage.Start(), StorageStatus::kOk); }

  // Makes a bundle of a book with the given numbers of documents and pictures,
  // and with strings and contents tables of the given bytes. Leaves the file
  // closed. Returns the BundleMaker's status.
  BundleStatus Make(std::uint16_t documents, std::uint16_t pictures, const Bytes& strings = Pattern(70, 1),
                    const Bytes& contents = Pattern(900, 2)) {
    BundleMaker maker(page);
    if (file.Open(storage, kPath, OpenMode::kCreate) != StorageStatus::kOk) {
      return BundleStatus::kStoreFailed;
    }
    BundleStatus status = maker.Begin(file);
    const auto good = [&status] { return status == BundleStatus::kOk; };
    status = good() ? maker.BeginTable(BundleTable::kStrings) : status;
    status = good() ? maker.Write(strings) : status;
    status = good() ? maker.BeginTable(BundleTable::kSpine) : status;
    for (std::uint32_t n = 0; n < documents && good(); ++n) {
      status = maker.WriteFile(FileNumber(n, 1));
    }
    status = good() ? maker.BeginTable(BundleTable::kPictures) : status;
    for (std::uint32_t n = 0; n < pictures && good(); ++n) {
      status = maker.WriteFile(FileNumber(5000 + n, 4));
    }
    status = good() ? maker.BeginTable(BundleTable::kContents) : status;
    status = good() ? maker.Write(contents) : status;
    status = good() ? maker.BeginTable(BundleTable::kPaths) : status;
    status = good() ? maker.Write(Pattern(bn::epub::BundlePathsBytes(documents, pictures), 3)) : status;
    status = good() ? maker.Finish(BookOf(documents, pictures)) : status;
    if (good()) {
      while (maker.Step()) {
      }
      status = maker.Status();
    }
    file.Close();
    return status;
  }

  // Opens the file for update, and opens the bundle in it.
  BundleStatus Open() {
    bundle.Close();
    if (file.Open(storage, kPath, OpenMode::kUpdate) != StorageStatus::kOk) {
      return BundleStatus::kStoreFailed;
    }
    return bundle.Open(file);
  }

  // Writes a segment where the segments end, in two writes, and fills in its
  // record for the chapter numbered `n`. Returns false if storage failed.
  bool WriteSegment(std::uint32_t n, const Bytes& bytes, BundleChapter& record) {
    record = ChapterNumber(n, bundle.DataEnd(), static_cast<std::uint32_t>(bytes.size()));
    const std::size_t half = bytes.size() / 2;
    return file.Seek(bundle.DataEnd()) && file.Write(std::span(bytes).first(half)) &&
           file.Write(std::span(bytes).subspan(half));
  }

  const Bytes& OnCard() const { return storage.Contents(kPath); }

  FakeStorage storage;
  alignas(4) std::array<std::uint8_t, 4096> fileBuffer{};
  alignas(4) std::array<std::uint8_t, 4096> page{};
  BlockFile file{fileBuffer};
  Bundle bundle{page};
};

TEST(ChapterState, EveryStateHasAName) {
  EXPECT_STREQ(bn::epub::ChapterStateName(ChapterState::kNotImported), "not imported");
  EXPECT_STREQ(bn::epub::ChapterStateName(ChapterState::kWhole), "whole");
  EXPECT_STREQ(bn::epub::ChapterStateName(ChapterState::kCutShort), "cut short");
  EXPECT_STREQ(bn::epub::ChapterStateName(ChapterState::kNotDocument), "no document");
  EXPECT_STREQ(bn::epub::ChapterStateName(ChapterState::kRefused), "refused");
  EXPECT_STREQ(bn::epub::ChapterStateName(ChapterState::kStarted), "started");
}

TEST(BundleTable, EveryTableHasAName) {
  EXPECT_STREQ(bn::epub::BundleTableName(BundleTable::kStrings), "strings");
  EXPECT_STREQ(bn::epub::BundleTableName(BundleTable::kSpine), "spine");
  EXPECT_STREQ(bn::epub::BundleTableName(BundleTable::kPictures), "pictures");
  EXPECT_STREQ(bn::epub::BundleTableName(BundleTable::kContents), "contents");
  EXPECT_STREQ(bn::epub::BundleTableName(BundleTable::kPaths), "paths");
}

TEST(Bundle, OpensANewBundleAndReportsWhatItWasMadeFrom) {
  BundleFixture fixture;
  ASSERT_EQ(fixture.Make(5, 3), BundleStatus::kOk);
  ASSERT_EQ(fixture.Open(), BundleStatus::kOk);
  EXPECT_TRUE(fixture.bundle.IsOpen());
  EXPECT_EQ(fixture.bundle.Book(), BookOf(5, 3));
  EXPECT_EQ(fixture.bundle.DataEnd(), fixture.bundle.DataBegin()) << "no segment yet";
  EXPECT_EQ(fixture.bundle.DataBegin(), fixture.OnCard().size());

  for (std::size_t chapter = 0; chapter < 5; ++chapter) {
    EXPECT_EQ(fixture.bundle.ReadChapter(chapter), BundleChapter{}) << chapter;
  }
  EXPECT_EQ(fixture.bundle.Totals(), (BundleTotals{.notImported = 5, .characters = 0, .classCharacters = {}}));

  // The tables, each beginning where the previous one ended, and holding the
  // given bytes.
  const Bundle::Place strings = fixture.bundle.Table(BundleTable::kStrings);
  const Bundle::Place spine = fixture.bundle.Table(BundleTable::kSpine);
  const Bundle::Place pictures = fixture.bundle.Table(BundleTable::kPictures);
  const Bundle::Place contents = fixture.bundle.Table(BundleTable::kContents);
  EXPECT_EQ(strings.offset, 4096u);
  EXPECT_EQ(strings.bytes, 70u);
  EXPECT_EQ(spine.offset, 4096u + 70u);
  EXPECT_EQ(spine.bytes, 5u * 24u);
  EXPECT_EQ(pictures.offset, spine.offset + spine.bytes);
  EXPECT_EQ(pictures.bytes, 3u * 24u);
  EXPECT_EQ(contents.offset, pictures.offset + pictures.bytes);
  EXPECT_EQ(contents.bytes, 900u);
  const Bundle::Place paths = fixture.bundle.Table(BundleTable::kPaths);
  EXPECT_EQ(paths.offset, contents.offset + contents.bytes);
  EXPECT_EQ(paths.bytes, (8u * 6u) + 1u) << "six bytes for each file, and a bit for each document";
  Bytes got(900);
  ASSERT_EQ(fixture.bundle.ReadTable(BundleTable::kContents, 0, got), BundleStatus::kOk);
  EXPECT_EQ(got, Pattern(900, 2));
  got.resize(20);
  ASSERT_EQ(fixture.bundle.ReadTable(BundleTable::kStrings, 50, got), BundleStatus::kOk);
  EXPECT_EQ(got, Part(Pattern(70, 1), 50, 20));
  EXPECT_EQ(fixture.bundle.ReadTable(BundleTable::kStrings, 51, got), BundleStatus::kMisused) << "past its end";
}

// A table of strings: each string's length in two bytes, low byte first, and
// then its bytes.
Bytes StringsOf(const std::vector<std::string>& strings) {
  Bytes table;
  for (const std::string& text : strings) {
    table.push_back(static_cast<std::uint8_t>(text.size() & 0xFFU));
    table.push_back(static_cast<std::uint8_t>(text.size() >> 8U));
    table.insert(table.end(), text.begin(), text.end());
  }
  return table;
}

TEST(Bundle, ReadsEachOfTheBooksStringsByItself) {
  BundleFixture fixture;
  ASSERT_EQ(fixture.Make(2, 0, StringsOf({"A Title", "", "en-GB", std::string(300, 'u')})), BundleStatus::kOk);
  ASSERT_EQ(fixture.Open(), BundleStatus::kOk);
  std::array<std::uint8_t, 400> room{};
  const std::expected<std::string_view, BundleStatus> title = fixture.bundle.ReadString(BundleString::kTitle, room);
  ASSERT_TRUE(title.has_value());
  EXPECT_EQ(*title, "A Title");
  EXPECT_EQ(static_cast<const void*>(title->data()), static_cast<const void*>(room.data()))
      << "the text is in the caller's buffer";
  EXPECT_EQ(fixture.bundle.ReadString(BundleString::kAuthor, room), "");
  EXPECT_EQ(fixture.bundle.ReadString(BundleString::kLanguage, room), "en-GB");
  EXPECT_EQ(fixture.bundle.ReadString(BundleString::kIdentifier, room), std::string(300, 'u'));

  // ReadString() returns only as much of a string as fits in `small`.
  std::array<std::uint8_t, 3> small{};
  EXPECT_EQ(fixture.bundle.ReadString(BundleString::kTitle, small), "A T");
  EXPECT_EQ(fixture.bundle.ReadString(BundleString::kLanguage, std::span<std::uint8_t>()), "");
}

TEST(Bundle, ReturnsDamagedWhereALengthRunsPastTheEndOfTheStringsTable) {
  for (const Bytes& strings : {Bytes{}, Bytes{7}, StringsOf({"A Title"}), StringsOf({"A Title", "x", "en"}),
                               Part(StringsOf({"A Title", "", "en-GB", "id"}), 0, 18)}) {
    BundleFixture fixture;
    ASSERT_EQ(fixture.Make(1, 0, strings), BundleStatus::kOk);
    ASSERT_EQ(fixture.Open(), BundleStatus::kOk);
    std::array<std::uint8_t, 23> room{};
    EXPECT_EQ(fixture.bundle.ReadString(BundleString::kIdentifier, room), std::unexpected(BundleStatus::kDamaged))
        << strings.size();
    EXPECT_TRUE(fixture.bundle.IsOpen());
  }
  // The bundle reads a string that is completely within the table, even if a
  // later length extends past the table's end.
  BundleFixture fixture;
  Bytes strings = StringsOf({"A Title", "x"});
  strings.push_back(0xFF);
  strings.push_back(0xFF);
  ASSERT_EQ(fixture.Make(1, 0, strings), BundleStatus::kOk);
  ASSERT_EQ(fixture.Open(), BundleStatus::kOk);
  std::array<std::uint8_t, 23> room{};
  EXPECT_EQ(fixture.bundle.ReadString(BundleString::kAuthor, room), "x");
  EXPECT_EQ(fixture.bundle.ReadString(BundleString::kLanguage, room), std::unexpected(BundleStatus::kDamaged));
}

TEST(Bundle, ReadsNoStringWhenNotOpenOrWhileWorkIsInProgress) {
  BundleFixture fixture;
  ASSERT_EQ(fixture.Make(1, 0, StringsOf({"A Title", "", "en", ""})), BundleStatus::kOk);
  std::array<std::uint8_t, 23> room{};
  EXPECT_EQ(fixture.bundle.ReadString(BundleString::kLanguage, room), std::unexpected(BundleStatus::kMisused));
  ASSERT_EQ(fixture.Open(), BundleStatus::kOk);
  EXPECT_EQ(fixture.bundle.ReadString(static_cast<BundleString>(4), room), std::unexpected(BundleStatus::kMisused));
  ASSERT_EQ(fixture.bundle.BeginCheck(BundleTable::kStrings), BundleStatus::kOk);
  EXPECT_EQ(fixture.bundle.ReadString(BundleString::kLanguage, room), std::unexpected(BundleStatus::kMisused));
  while (fixture.bundle.Step()) {
  }
  EXPECT_EQ(fixture.bundle.ReadString(BundleString::kLanguage, room), "en");
}

TEST(Bundle, IsLaidOutAsTheFormatDefines) {
  BundleFixture fixture;
  ASSERT_EQ(fixture.Make(5, 3), BundleStatus::kOk);
  const Bytes& bytes = fixture.OnCard();

  // The header page.
  EXPECT_EQ(std::string(bytes.begin(), bytes.begin() + 4), "BNBK");
  EXPECT_EQ(U16(bytes, 4), bn::epub::kBundleFormat) << "the format's version";
  EXPECT_EQ(U16(bytes, 6), 3u);
  EXPECT_EQ(U16(bytes, 8), 7u);
  EXPECT_EQ(U32(bytes, 12), 1'234'567u);
  EXPECT_EQ(U32(bytes, 16), 0x5B7A1234u);
  EXPECT_EQ(U32(bytes, 20), 0xD1EC7000u);
  EXPECT_EQ(U32(bytes, 24), 0x9AC4A6E0u);
  EXPECT_EQ(U16(bytes, 28), 5u);
  EXPECT_EQ(U16(bytes, 30), 3u);
  EXPECT_EQ(U16(bytes, 32), 11u);
  EXPECT_EQ(U16(bytes, 34), 2u) << "what was amiss";
  EXPECT_EQ(U32(bytes, 36), 8192u) << "the slots begin on the page after the tables";
  EXPECT_EQ(U32(bytes, 40), 4096u) << "a slot of five records is one page";
  EXPECT_EQ(U32(bytes, 44), 16384u);
  // The five tables: where, how long, checksum.
  const std::array<std::uint32_t, 5> lengths = {70, 120, 72, 900, 49};
  std::uint32_t at = 4096;
  for (std::size_t table = 0; table < 5; ++table) {
    EXPECT_EQ(U32(bytes, 48 + (table * 12)), at) << table;
    EXPECT_EQ(U32(bytes, 52 + (table * 12)), lengths[table]) << table;
    EXPECT_EQ(U32(bytes, 56 + (table * 12)), Crc(bytes, at, at + lengths[table])) << table;
    at += lengths[table];
  }
  EXPECT_EQ(std::string(bytes.begin() + 108, bytes.begin() + 117), "tests 1.0");
  EXPECT_TRUE(std::all_of(bytes.begin() + 117, bytes.begin() + 4092, [](std::uint8_t byte) { return byte == 0; }));
  EXPECT_EQ(U32(bytes, 4092), Crc(bytes, 0, 4092));
  EXPECT_TRUE(std::all_of(bytes.begin() + at, bytes.begin() + 8192, [](std::uint8_t byte) { return byte == 0; }))
      << "nothing between the tables and the slots";

  // A file's record: the third document of the spine.
  const std::size_t third = 4096 + 70 + (2 * 24);
  const BundleFile file = FileNumber(2, 1);
  EXPECT_EQ(U32(bytes, third), file.entry.headerOffset);
  EXPECT_EQ(U32(bytes, third + 4), file.entry.compressedSize);
  EXPECT_EQ(U32(bytes, third + 8), file.entry.size);
  EXPECT_EQ(U32(bytes, third + 12), file.entry.crc32);
  EXPECT_EQ(U16(bytes, third + 16), file.entry.method);
  EXPECT_EQ(U16(bytes, third + 18), file.entry.flags);
  EXPECT_EQ(U16(bytes, third + 20), file.entry.nameLength);
  EXPECT_EQ(bytes[third + 22], 1);
  EXPECT_EQ(bytes[third + 23], 2);

  // The slots: the first is the one in force.
  const std::array<std::uint32_t, 2> sequences = {2, 1};
  for (std::size_t slot = 0; slot < 2; ++slot) {
    const std::size_t begin = 8192 + (slot * 4096);
    EXPECT_EQ(Part(bytes, begin, 4), (Bytes{'B', 'N', 'S', 'L'}));
    EXPECT_EQ(U32(bytes, begin + 4), sequences[slot]);
    EXPECT_EQ(U32(bytes, begin + 8), 24u + (5u * 88u)) << "the bytes it uses";
    EXPECT_EQ(U32(bytes, begin + 12), 16384u) << "where the segments end";
    EXPECT_EQ(U16(bytes, begin + 16), 5u);
    EXPECT_EQ(U16(bytes, begin + 18), 88u);
    EXPECT_EQ(U32(bytes, begin + 460), Crc(bytes, begin, begin + 460));
  }
  EXPECT_EQ(bytes.size(), 16384u);

  // A chapter's record.
  ASSERT_EQ(fixture.Open(), BundleStatus::kOk);
  BundleChapter record;
  ASSERT_TRUE(fixture.WriteSegment(3, Pattern(700, 9), record));
  ASSERT_EQ(fixture.bundle.Commit(3, record), BundleStatus::kOk);
  const Bytes& after = fixture.OnCard();
  const std::size_t begin = 8192 + 4096 + 20 + (3 * 88);
  EXPECT_EQ(U32(after, 8192 + 4096 + 4), 3u) << "the other slot, with the next sequence number";
  EXPECT_EQ(after[begin], 2) << "cut short";
  EXPECT_EQ(after[begin + 1], 5);
  EXPECT_EQ(U16(after, begin + 2), 9u);
  EXPECT_EQ(U32(after, begin + 4), 16384u);
  EXPECT_EQ(U32(after, begin + 8), 700u);
  EXPECT_EQ(U32(after, begin + 12), 660u);
  EXPECT_EQ(U32(after, begin + 16), 40u);
  EXPECT_EQ(U32(after, begin + 20), 0xD0000003u);
  EXPECT_EQ(U32(after, begin + 24), 13u);
  EXPECT_EQ(U32(after, begin + 28), 1051u);
  for (std::size_t i = 0; i < 6; ++i) {
    EXPECT_EQ(U32(after, begin + 32 + (i * 4)), 300u + i);
  }
  for (std::size_t i = 0; i < 32; ++i) {
    EXPECT_EQ(after[begin + 56 + i], 3 + i);
  }
  EXPECT_EQ(U32(after, 8192 + 4096 + 12), 16384u + 1024u) << "the segments end at the end of the segment's last sector";
  EXPECT_EQ(U32(after, 8192 + 4096 + 460), Crc(after, 8192 + 4096, 8192 + 4096 + 460));
}

TEST(Bundle, SizesASlotAsItsRecordsPaddedToWholePages) {
  EXPECT_EQ(BundleSlotBytes(0), 4096u);
  EXPECT_EQ(BundleSlotBytes(1), 4096u);
  EXPECT_EQ(BundleSlotBytes(46), 4096u) << "24 bytes and 46 records of 88 bytes total 4,072";
  EXPECT_EQ(BundleSlotBytes(47), 8192u);
  EXPECT_EQ(BundleSlotBytes(279), 24576u) << "exactly six pages";
  EXPECT_EQ(BundleSlotBytes(280), 28672u);
  EXPECT_EQ(BundleSlotBytes(2014), 180224u);
  EXPECT_EQ(BundleSlotBytes(65535), 5767168u);
}

TEST(Bundle, ReturnsTheRecordsOfTheSpineAndOfThePictures) {
  BundleFixture fixture;
  // Enough of each to fill several pages of the file.
  ASSERT_EQ(fixture.Make(400, 300), BundleStatus::kOk);
  ASSERT_EQ(fixture.Open(), BundleStatus::kOk);
  for (const std::uint32_t n : {0U, 1U, 166U, 167U, 168U, 399U}) {
    const std::expected<BundleFile, BundleStatus> file = fixture.bundle.ReadSpine(n);
    ASSERT_TRUE(file.has_value());
    ExpectSameFile(*file, FileNumber(n, 1), "document " + std::to_string(n));
  }
  for (const std::uint32_t n : {0U, 150U, 299U}) {
    const std::expected<BundleFile, BundleStatus> file = fixture.bundle.ReadPicture(n);
    ASSERT_TRUE(file.has_value());
    ExpectSameFile(*file, FileNumber(5000 + n, 4), "picture " + std::to_string(n));
  }
  EXPECT_EQ(fixture.bundle.ReadSpine(400), std::unexpected(BundleStatus::kMisused));
  EXPECT_EQ(fixture.bundle.ReadPicture(300), std::unexpected(BundleStatus::kMisused));
  EXPECT_EQ(fixture.bundle.ReadChapter(400), std::unexpected(BundleStatus::kMisused));
}

TEST(Bundle, ChecksATableAgainstItsChecksum) {
  BundleFixture fixture;
  ASSERT_EQ(fixture.Make(400, 300, Pattern(70, 1), Pattern(9'000, 2)), BundleStatus::kOk);
  ASSERT_EQ(fixture.Open(), BundleStatus::kOk);
  for (const BundleTable table : {BundleTable::kStrings, BundleTable::kSpine, BundleTable::kPictures,
                                  BundleTable::kContents, BundleTable::kPaths}) {
    EXPECT_EQ(fixture.bundle.Check(table), BundleStatus::kOk) << int{std::to_underlying(table)};
  }
  // After a change to one bit of a table, only the check of that table fails.
  // The bundle stays open, because its header and slots are unchanged.
  for (std::size_t spoiled = 0; spoiled < 5; ++spoiled) {
    const Bundle::Place place = fixture.bundle.Table(static_cast<BundleTable>(spoiled));
    Bytes& bytes = fixture.storage.entries.at(kPath).data;
    bytes[place.offset + place.bytes - 1] ^= 0x10U;
    ASSERT_EQ(fixture.Open(), BundleStatus::kOk) << "opening does not read the tables";
    for (std::size_t table = 0; table < 5; ++table) {
      EXPECT_EQ(fixture.bundle.Check(static_cast<BundleTable>(table)),
                table == spoiled ? BundleStatus::kDamaged : BundleStatus::kOk)
          << spoiled << " " << table;
    }
    EXPECT_TRUE(fixture.bundle.IsOpen());
    bytes[place.offset + place.bytes - 1] ^= 0x10U;
  }
  // An empty table passes its check.
  BundleFixture empty;
  ASSERT_EQ(empty.Make(0, 0, {}, {}), BundleStatus::kOk);
  ASSERT_EQ(empty.Open(), BundleStatus::kOk);
  EXPECT_EQ(empty.bundle.Check(BundleTable::kSpine), BundleStatus::kOk);
  EXPECT_EQ(empty.bundle.Totals().notImported, 0u);
}

TEST(Bundle, CommitsChaptersAndFindsThemAgainWhenOpened) {
  BundleFixture fixture;
  ASSERT_EQ(fixture.Make(5, 0), BundleStatus::kOk);
  ASSERT_EQ(fixture.Open(), BundleStatus::kOk);
  const std::uint32_t begin = fixture.bundle.DataBegin();

  // Each segment begins on the sector boundary after the previous segment,
  // whatever the order of the chapters.
  std::map<std::size_t, BundleChapter> committed;
  std::map<std::size_t, Bytes> segments;
  std::uint32_t end = begin;
  std::uint32_t sequence = 2;
  for (const auto& [chapter, bytes] : std::vector<std::pair<std::size_t, std::size_t>>{{2, 700}, {0, 512}, {4, 3000}}) {
    BundleChapter record;
    segments[chapter] = Pattern(bytes, static_cast<std::uint32_t>(chapter));
    ASSERT_EQ(fixture.bundle.DataEnd(), end);
    ASSERT_TRUE(fixture.WriteSegment(static_cast<std::uint32_t>(chapter), segments[chapter], record));
    EXPECT_EQ(record.segmentOffset, end);
    ASSERT_EQ(fixture.bundle.Commit(chapter, record), BundleStatus::kOk);
    committed[chapter] = record;
    end += static_cast<std::uint32_t>(((bytes + 511) / 512) * 512);
    EXPECT_EQ(fixture.bundle.DataEnd(), end) << "padded to the end of its sector";
    EXPECT_EQ(fixture.bundle.Sequence(), ++sequence);
    EXPECT_EQ(fixture.OnCard().size(), end);
  }

  for (int opened = 0; opened < 2; ++opened) {
    for (std::size_t chapter = 0; chapter < 5; ++chapter) {
      const std::expected<BundleChapter, BundleStatus> record = fixture.bundle.ReadChapter(chapter);
      ASSERT_TRUE(record.has_value());
      EXPECT_EQ(*record, committed.contains(chapter) ? committed[chapter] : BundleChapter{}) << chapter;
      if (committed.contains(chapter)) {
        const Bytes& bytes = fixture.OnCard();
        EXPECT_EQ(
            Bytes(bytes.begin() + record->segmentOffset, bytes.begin() + record->segmentOffset + record->segmentBytes),
            segments[chapter]);
        // Zeros fill the rest of the segment's last sector.
        const std::size_t sectorEnd = ((std::size_t{record->segmentOffset} + record->segmentBytes + 511) / 512) * 512;
        EXPECT_TRUE(std::all_of(bytes.begin() + record->segmentOffset + record->segmentBytes,
                                bytes.begin() + static_cast<std::ptrdiff_t>(sectorEnd),
                                [](std::uint8_t byte) { return byte == 0; }));
      }
    }
    EXPECT_EQ(fixture.bundle.DataEnd(), end);
    EXPECT_EQ(fixture.bundle.Sequence(), 5u);
    EXPECT_EQ(fixture.bundle.Totals().notImported, 2u);
    EXPECT_EQ(fixture.bundle.Totals().characters, 1034u + 1000u + 1068u);
    EXPECT_EQ(fixture.bundle.Totals().classCharacters[3], 203u + 3u + 403u);
    ASSERT_EQ(fixture.Open(), BundleStatus::kOk);  // The second pass checks what the card holds.
  }
}

TEST(Bundle, WritesTheSlotsAlternatelyAndNeverTheOneInForce) {
  BundleFixture fixture;
  ASSERT_EQ(fixture.Make(5, 0), BundleStatus::kOk);
  ASSERT_EQ(fixture.Open(), BundleStatus::kOk);
  const std::array<std::size_t, 2> slots = {8192, 12288};
  std::size_t inForce = 0;
  for (std::uint32_t n = 0; n < 5; ++n) {
    const Bytes before = fixture.OnCard();
    BundleChapter record;
    ASSERT_TRUE(fixture.WriteSegment(n, Pattern(100 + n, n), record));
    fixture.storage.written.clear();
    ASSERT_EQ(fixture.bundle.Commit(n, record), BundleStatus::kOk);
    const Bytes& after = fixture.OnCard();
    EXPECT_EQ(Part(after, slots[inForce], 4096), Part(before, slots[inForce], 4096))
        << "the slot in force is unchanged";
    EXPECT_EQ(Part(after, 0, 8192), Part(before, 0, 8192)) << "and so are the header and tables";
    // A commit writes the rest of the segment's sector, and one slot.
    ASSERT_EQ(fixture.storage.written.size(), 2u);
    EXPECT_EQ(fixture.storage.written[0].offset, record.segmentOffset + record.segmentBytes);
    EXPECT_EQ(fixture.storage.written[1].offset, slots[1 - inForce]);
    EXPECT_EQ(fixture.storage.written[1].size, 4096u);
    inForce = 1 - inForce;
    EXPECT_EQ(U32(after, slots[inForce] + 4), 3u + n);
  }
}

TEST(Bundle, StoresARecordThatSpansTwoPagesAndASlotThatFillsItsLastPage) {
  // The record of the 47th chapter begins 4,068 bytes into the slot, and so
  // spans two pages. A slot of 279 records fills exactly six pages, with its
  // checksum in the last four bytes.
  for (const std::uint16_t documents : {std::uint16_t{100}, std::uint16_t{279}}) {
    BundleFixture fixture;
    ASSERT_EQ(fixture.Make(documents, 0), BundleStatus::kOk);
    ASSERT_EQ(fixture.Open(), BundleStatus::kOk);
    std::map<std::size_t, BundleChapter> committed;
    for (const std::uint32_t chapter : {46U, 45U, 47U, 93U, static_cast<std::uint32_t>(documents - 1), 46U}) {
      BundleChapter record;
      ASSERT_TRUE(
          fixture.WriteSegment(chapter + static_cast<std::uint32_t>(committed.size()), Pattern(600, chapter), record));
      ASSERT_EQ(fixture.bundle.Commit(chapter, record), BundleStatus::kOk) << chapter;
      committed[chapter] = record;
    }
    for (int opened = 0; opened < 2; ++opened) {
      for (std::size_t chapter = 0; chapter < documents; ++chapter) {
        const std::expected<BundleChapter, BundleStatus> record = fixture.bundle.ReadChapter(chapter);
        ASSERT_TRUE(record.has_value());
        ASSERT_EQ(*record, committed.contains(chapter) ? committed[chapter] : BundleChapter{}) << chapter;
      }
      EXPECT_EQ(fixture.bundle.Totals().notImported, documents - 5u);
      ASSERT_EQ(fixture.Open(), BundleStatus::kOk);
    }
  }
}

// Returns the indexes of the pages that a commit wrote in the slot at `slot`,
// in the order in which the commit wrote them. Checks that the commit wrote
// only these pages and the end of a segment's last sector.
std::vector<std::size_t> SlotPagesWritten(const BundleFixture& fixture, std::size_t slot) {
  std::vector<std::size_t> pages;
  for (const FakeStorage::ReadCall& write : fixture.storage.written) {
    if (write.offset >= fixture.bundle.DataBegin()) {
      continue;  // The rest of the segment's last sector.
    }
    EXPECT_GE(write.offset, slot);
    EXPECT_EQ((write.offset - slot) % 4096, 0u);
    EXPECT_EQ(write.size, 4096u);
    pages.push_back((write.offset - slot) / 4096);
  }
  return pages;
}

// Returns the indexes of the pages that a commit read from the slot at `slot`,
// in the order in which the commit read them. Checks that the commit read
// only these pages.
std::vector<std::size_t> SlotPagesRead(const BundleFixture& fixture, std::size_t slot) {
  std::vector<std::size_t> pages;
  for (const FakeStorage::ReadCall& read : fixture.storage.reads) {
    EXPECT_GE(read.offset, slot);
    EXPECT_LT(read.offset, fixture.bundle.DataBegin());
    EXPECT_EQ((read.offset - slot) % 4096, 0u);
    EXPECT_EQ(read.size, 4096u);
    pages.push_back((read.offset - slot) / 4096);
  }
  return pages;
}

TEST(Bundle, WritesOnlyThePagesThatChangeOnceItHasCommittedSinceOpening) {
  // The slots of a book of 279 documents fill six pages exactly. The record of
  // chapter n is 20 + 88 * n bytes into a slot. The record of chapter 46
  // therefore spans the first two pages, and the record of chapter 278 is the
  // last record before the checksum.
  BundleFixture fixture;
  ASSERT_EQ(fixture.Make(279, 0), BundleStatus::kOk);
  ASSERT_EQ(fixture.Open(), BundleStatus::kOk);
  const std::array<std::size_t, 2> slots = {fixture.bundle.DataBegin() - (2 * 24576),
                                            fixture.bundle.DataBegin() - 24576};
  std::size_t inForce = 0;
  std::map<std::size_t, BundleChapter> committed;
  struct Commit {
    std::uint32_t chapter;
    std::size_t bytes;
    std::vector<std::size_t> pages;  // The pages that it writes in the slot not in force.
    std::vector<std::size_t> reads;  // The pages of the slot in force that it reads from the card.
  };
  const auto commit = [&](const Commit& each) {
    BundleChapter record;
    if (each.bytes == 0) {
      record.state = ChapterState::kNotDocument;
    } else {
      ASSERT_TRUE(fixture.WriteSegment(each.chapter, Pattern(each.bytes, each.chapter), record));
    }
    fixture.storage.written.clear();
    fixture.storage.reads.clear();
    ASSERT_EQ(fixture.bundle.Commit(each.chapter, record), BundleStatus::kOk);
    EXPECT_EQ(SlotPagesWritten(fixture, slots[1 - inForce]), each.pages) << "chapter " << each.chapter;
    EXPECT_EQ(SlotPagesRead(fixture, slots[inForce]), each.reads) << "chapter " << each.chapter;
    committed[each.chapter] = record;
    inForce = 1 - inForce;
  };
  // The first commit after opening copies the whole slot. BeginCommit() reads
  // the chapter's current record, which loads that record's page into the
  // file's buffer, so the copy does not read that page from the card again.
  commit({.chapter = 10, .bytes = 700, .pages = {0, 1, 2, 3, 4, 5}, .reads = {0, 1, 2, 3, 4, 5}});
  // A later commit writes the first page, the last page, the pages of its own
  // record, and the pages of the previous commit's record. Here, the previous
  // commit's record (chapter 10) is on the first page. The commit begins with
  // the page that the previous commit wrote last, because that page is still in
  // memory, and reads the other pages from the card.
  commit({.chapter = 100, .bytes = 512, .pages = {5, 0, 2}, .reads = {2, 0}});
  // The record of chapter 46 spans two pages, and the file's buffer holds only
  // one, so the commit reads the first page again to copy it.
  commit({.chapter = 46, .bytes = 3000, .pages = {2, 0, 1, 5}, .reads = {0, 1, 0, 5}});
  commit({.chapter = 46, .bytes = 0, .pages = {5, 0, 1}, .reads = {0, 1, 0}});
  commit({.chapter = 278, .bytes = 1, .pages = {1, 0, 5}, .reads = {5, 0}});
  commit({.chapter = 0, .bytes = 0, .pages = {5, 0}, .reads = {0}});
  // The page in memory holds the record of chapter 0, so the commit does not
  // read that page.
  commit({.chapter = 0, .bytes = 900, .pages = {0, 5}, .reads = {5}});
  for (int opened = 0; opened < 2; ++opened) {
    for (std::size_t chapter = 0; chapter < 279; ++chapter) {
      const std::expected<BundleChapter, BundleStatus> record = fixture.bundle.ReadChapter(chapter);
      ASSERT_TRUE(record.has_value());
      ASSERT_EQ(*record, committed.contains(chapter) ? committed[chapter] : BundleChapter{}) << chapter;
    }
    EXPECT_EQ(fixture.bundle.Sequence(), 9u);
    ASSERT_EQ(fixture.Open(), BundleStatus::kOk);
  }
  // The first commit after another opening copies the whole slot again.
  commit({.chapter = 200, .bytes = 0, .pages = {0, 1, 2, 3, 4, 5}, .reads = {4, 0, 1, 2, 3, 5}});
  commit({.chapter = 201, .bytes = 0, .pages = {5, 0, 4}, .reads = {4, 0}});
}

TEST(Bundle, ReadsNothingToCommitToASlotOfOnePageThatItHolds) {
  // The slots of a book of 40 documents are one page long. Opening leaves the
  // page of the slot in force in memory, and each commit leaves the page that
  // it wrote, so neither a commit nor ReadChapter() reads the card.
  BundleFixture fixture;
  ASSERT_EQ(fixture.Make(40, 0), BundleStatus::kOk);
  ASSERT_EQ(fixture.Open(), BundleStatus::kOk);
  fixture.storage.reads.clear();
  std::map<std::size_t, BundleChapter> committed;
  for (const std::uint32_t chapter : {3U, 4U, 39U, 0U, 4U}) {
    BundleChapter record;
    ASSERT_TRUE(
        fixture.WriteSegment(chapter + static_cast<std::uint32_t>(committed.size()), Pattern(700, chapter), record));
    ASSERT_EQ(fixture.bundle.Commit(chapter, record), BundleStatus::kOk) << chapter;
    committed[chapter] = record;
    for (std::size_t each = 0; each < 40; ++each) {
      const std::expected<BundleChapter, BundleStatus> read = fixture.bundle.ReadChapter(each);
      ASSERT_TRUE(read.has_value());
      ASSERT_EQ(*read, committed.contains(each) ? committed[each] : BundleChapter{}) << each;
    }
  }
  EXPECT_TRUE(fixture.storage.reads.empty());

  // A check of a table overwrites the page in memory. The next commit then
  // reads the slot's page once, for the chapter's current record, and copies
  // it from the file's buffer.
  ASSERT_EQ(fixture.bundle.Check(BundleTable::kContents), BundleStatus::kOk);
  fixture.storage.reads.clear();
  BundleChapter record;
  ASSERT_TRUE(fixture.WriteSegment(7, Pattern(300, 7), record));
  ASSERT_EQ(fixture.bundle.Commit(7, record), BundleStatus::kOk);
  committed[7] = record;
  EXPECT_EQ(fixture.storage.reads.size(), 1u);

  ASSERT_EQ(fixture.Open(), BundleStatus::kOk);
  EXPECT_EQ(fixture.bundle.Sequence(), 8u);
  for (std::size_t each = 0; each < 40; ++each) {
    const std::expected<BundleChapter, BundleStatus> read = fixture.bundle.ReadChapter(each);
    ASSERT_TRUE(read.has_value());
    EXPECT_EQ(*read, committed.contains(each) ? committed[each] : BundleChapter{}) << each;
  }
}

TEST(Bundle, LeavesTheSameBytesWhetherACommitCopiesTheWholeSlotOrOnlyThePagesThatChange) {
  // The test makes the same commits to two bundles of the same book. It opens
  // the first bundle once, so the commits after the first write only the pages
  // that change. It opens the second bundle again before each commit, so each
  // commit copies the whole slot.
  BundleFixture once;
  BundleFixture again;
  ASSERT_EQ(once.Make(279, 3), BundleStatus::kOk);
  ASSERT_EQ(again.Make(279, 3), BundleStatus::kOk);
  ASSERT_EQ(once.Open(), BundleStatus::kOk);
  // The chapter of each commit, and the length of its segment, or 0 for a
  // chapter that has no segment.
  const std::array<std::uint32_t, 12> chapters = {10, 100, 46, 46, 278, 0, 139, 92, 93, 139, 47, 10};
  const std::array<std::size_t, 12> lengths = {700, 0, 512, 1, 3000, 0, 900, 100, 0, 0, 4096, 0};
  for (std::uint32_t n = 0; n < chapters.size(); ++n) {
    ASSERT_EQ(again.Open(), BundleStatus::kOk);
    for (BundleFixture* fixture : {&once, &again}) {
      BundleChapter record;
      if (lengths[n] == 0) {
        record.state = ChapterState::kRefused;
        record.reason = static_cast<std::uint8_t>(n);
      } else {
        ASSERT_TRUE(fixture->WriteSegment(n, Pattern(lengths[n], n), record));
      }
      ASSERT_EQ(fixture->bundle.Commit(chapters[n], record), BundleStatus::kOk) << chapters[n];
    }
    ASSERT_EQ(once.OnCard(), again.OnCard()) << "after committing chapter " << chapters[n];
  }
}

TEST(Bundle, CountsOnlyTheLastCommitOfAChapterInTheTotals) {
  BundleFixture fixture;
  ASSERT_EQ(fixture.Make(3, 0), BundleStatus::kOk);
  ASSERT_EQ(fixture.Open(), BundleStatus::kOk);
  BundleChapter first;
  ASSERT_TRUE(fixture.WriteSegment(4, Pattern(900, 1), first));
  ASSERT_EQ(fixture.bundle.Commit(1, first), BundleStatus::kOk);
  BundleChapter second;
  ASSERT_TRUE(fixture.WriteSegment(6, Pattern(300, 2), second));
  ASSERT_EQ(fixture.bundle.Commit(1, second), BundleStatus::kOk);
  EXPECT_EQ(second.segmentOffset, first.segmentOffset + 1024) << "the old segment is left where it is";

  for (int opened = 0; opened < 2; ++opened) {
    const std::expected<BundleChapter, BundleStatus> record = fixture.bundle.ReadChapter(1);
    ASSERT_TRUE(record.has_value());
    EXPECT_EQ(*record, second);
    BundleTotals expected{.notImported = 2, .characters = second.characters, .classCharacters = {}};
    std::ranges::copy(second.classCharacters, expected.classCharacters.begin());
    EXPECT_EQ(fixture.bundle.Totals(), expected) << "as counted when opened, and as kept while open";
    ASSERT_EQ(fixture.Open(), BundleStatus::kOk);
  }
}

TEST(Bundle, CountsAStartedChapterAsNotImportedAndItsTextOnlyByClass) {
  BundleFixture fixture;
  ASSERT_EQ(fixture.Make(3, 0), BundleStatus::kOk);
  ASSERT_EQ(fixture.Open(), BundleStatus::kOk);
  BundleChapter started;
  ASSERT_TRUE(fixture.WriteSegment(4, Pattern(900, 1), started));
  started.state = ChapterState::kStarted;
  ASSERT_EQ(fixture.bundle.Commit(1, started), BundleStatus::kOk);
  for (int opened = 0; opened < 2; ++opened) {
    const std::expected<BundleChapter, BundleStatus> record = fixture.bundle.ReadChapter(1);
    ASSERT_TRUE(record.has_value());
    EXPECT_EQ(*record, started);
    BundleTotals expected{.notImported = 3, .characters = 0, .classCharacters = {}};
    std::ranges::copy(started.classCharacters, expected.classCharacters.begin());
    EXPECT_EQ(fixture.bundle.Totals(), expected) << "as kept while open, and as counted when opened";
    ASSERT_EQ(fixture.Open(), BundleStatus::kOk);
  }
  // The record of the whole chapter replaces the record of its start.
  BundleChapter whole;
  ASSERT_TRUE(fixture.WriteSegment(6, Pattern(300, 2), whole));
  EXPECT_EQ(whole.segmentOffset, started.segmentOffset + 1024);
  ASSERT_EQ(fixture.bundle.Commit(1, whole), BundleStatus::kOk);
  for (int opened = 0; opened < 2; ++opened) {
    BundleTotals expected{.notImported = 2, .characters = whole.characters, .classCharacters = {}};
    std::ranges::copy(whole.classCharacters, expected.classCharacters.begin());
    EXPECT_EQ(fixture.bundle.Totals(), expected) << "as kept while open, and as counted when opened";
    ASSERT_EQ(fixture.Open(), BundleStatus::kOk);
  }
}

TEST(Bundle, CommitsAChapterThatHasNoSegment) {
  BundleFixture fixture;
  ASSERT_EQ(fixture.Make(3, 0), BundleStatus::kOk);
  ASSERT_EQ(fixture.Open(), BundleStatus::kOk);
  const std::uint32_t end = fixture.bundle.DataEnd();
  BundleChapter none;
  none.state = ChapterState::kNotDocument;
  fixture.storage.written.clear();
  const int syncs = fixture.storage.syncs;
  ASSERT_EQ(fixture.bundle.Commit(2, none), BundleStatus::kOk);
  EXPECT_EQ(fixture.bundle.DataEnd(), end);
  EXPECT_EQ(fixture.storage.written.size(), 1u) << "the slot, and nothing else";
  EXPECT_EQ(fixture.storage.syncs, syncs + 1);
  BundleChapter refused;
  refused.state = ChapterState::kRefused;
  refused.reason = 4;
  ASSERT_EQ(fixture.bundle.Commit(0, refused), BundleStatus::kOk);
  ASSERT_EQ(fixture.Open(), BundleStatus::kOk);
  std::expected<BundleChapter, BundleStatus> record = fixture.bundle.ReadChapter(2);
  ASSERT_TRUE(record.has_value());
  EXPECT_EQ(*record, none);
  record = fixture.bundle.ReadChapter(0);
  ASSERT_TRUE(record.has_value());
  EXPECT_EQ(*record, refused);
  EXPECT_EQ(fixture.bundle.Totals().notImported, 1u);
}

TEST(Bundle, TracesEachStepOfACommitAndTheWholeCommit) {
  using Records = std::vector<std::pair<bn::core::SpanId, std::uint32_t>>;
  BundleFixture fixture;
  ASSERT_EQ(fixture.Make(3, 0), BundleStatus::kOk);
  ASSERT_EQ(fixture.Open(), BundleStatus::kOk);
  BundleChapter record;
  ASSERT_TRUE(fixture.WriteSegment(1, Pattern(700, 1), record));
  bn::test::TraceFixture<16> trace;
  const auto recorded = [&trace] {
    std::array<bn::core::TraceRecord, 16> records{};
    const std::size_t count = trace.tracer.Drain(records);
    Records out;
    for (std::size_t i = 0; i < count; ++i) {
      EXPECT_EQ(records[i].kind, bn::core::TraceKind::kSpan);
      out.emplace_back(records[i].id, records[i].arg);
    }
    return out;
  };
  ASSERT_EQ(fixture.bundle.Commit(1, record), BundleStatus::kOk);
  EXPECT_EQ(recorded(), (Records{{bn::epub::kSpanCommitFill, 0},
                                 {bn::epub::kSpanCommitSyncSegment, 0},
                                 {bn::epub::kSpanCommitCopy, 0},
                                 {bn::epub::kSpanCommitSyncSlot, 0},
                                 {bn::epub::kSpanBundleCommit, 1}}));
  // For a chapter without a segment, a commit writes only the slot.
  BundleChapter none;
  none.state = ChapterState::kNotDocument;
  ASSERT_EQ(fixture.bundle.Commit(2, none), BundleStatus::kOk);
  EXPECT_EQ(
      recorded(),
      (Records{{bn::epub::kSpanCommitCopy, 0}, {bn::epub::kSpanCommitSyncSlot, 0}, {bn::epub::kSpanBundleCommit, 2}}));
}

TEST(Bundle, RejectsAnInvalidCommit) {
  BundleFixture fixture;
  ASSERT_EQ(fixture.Make(3, 0), BundleStatus::kOk);
  ASSERT_EQ(fixture.Open(), BundleStatus::kOk);
  BundleChapter record;
  ASSERT_TRUE(fixture.WriteSegment(1, Pattern(700, 1), record));
  const Bytes before = fixture.OnCard();

  EXPECT_EQ(fixture.bundle.Commit(3, record), BundleStatus::kMisused) << "no such chapter";
  BundleChapter wrong = record;
  wrong.segmentOffset += 512;
  wrong.segmentBytes = 100;
  wrong.directoryOffset = 0;
  ASSERT_LE(wrong.segmentOffset + wrong.segmentBytes, fixture.OnCard().size()) << "it is all in the file";
  EXPECT_EQ(fixture.bundle.Commit(1, wrong), BundleStatus::kMisused) << "not where the segments end";
  wrong = record;
  wrong.segmentBytes = 701;
  EXPECT_EQ(fixture.bundle.Commit(1, wrong), BundleStatus::kMisused) << "longer than was written";
  wrong = record;
  wrong.directoryOffset = 661;
  EXPECT_EQ(fixture.bundle.Commit(1, wrong), BundleStatus::kMisused)
      << "a directory that runs past the end of its segment";
  wrong = record;
  wrong.state = static_cast<ChapterState>(6);
  EXPECT_EQ(fixture.bundle.Commit(1, wrong), BundleStatus::kMisused) << "a state that does not exist";
  wrong = BundleChapter{};
  wrong.segmentOffset = record.segmentOffset;
  EXPECT_EQ(fixture.bundle.Commit(1, wrong), BundleStatus::kMisused) << "an offset, and no segment";

  EXPECT_EQ(fixture.OnCard(), before) << "none of which wrote anything";
  EXPECT_TRUE(fixture.bundle.IsOpen());
  EXPECT_EQ(fixture.bundle.Commit(1, record), BundleStatus::kOk) << "and the bundle still works";
}

TEST(Bundle, UsesTheOlderSlotWhenTheNewerIsDamaged) {
  BundleFixture fixture;
  ASSERT_EQ(fixture.Make(5, 0), BundleStatus::kOk);
  ASSERT_EQ(fixture.Open(), BundleStatus::kOk);
  BundleChapter first;
  ASSERT_TRUE(fixture.WriteSegment(0, Pattern(700, 1), first));
  ASSERT_EQ(fixture.bundle.Commit(0, first), BundleStatus::kOk);
  BundleChapter second;
  ASSERT_TRUE(fixture.WriteSegment(1, Pattern(700, 2), second));
  ASSERT_EQ(fixture.bundle.Commit(1, second), BundleStatus::kOk);
  // The second commit wrote slot 0, which is therefore the newer slot.
  Bytes& bytes = fixture.storage.entries.at(kPath).data;
  ASSERT_EQ(U32(bytes, 8192 + 4), 4u);
  bytes[8192 + 300] ^= 0x01U;

  ASSERT_EQ(fixture.Open(), BundleStatus::kOk);
  EXPECT_EQ(fixture.bundle.Sequence(), 3u);
  std::expected<BundleChapter, BundleStatus> record = fixture.bundle.ReadChapter(0);
  ASSERT_TRUE(record.has_value());
  EXPECT_EQ(*record, first);
  record = fixture.bundle.ReadChapter(1);
  ASSERT_TRUE(record.has_value());
  EXPECT_EQ(*record, BundleChapter{}) << "the chapter that the damaged slot recorded reads as not imported";
  EXPECT_EQ(fixture.bundle.DataEnd(), second.segmentOffset)
      << "and the next segment is written where that chapter's segment began";
  EXPECT_EQ(fixture.bundle.Totals().notImported, 4u);

  // The next commit overwrites the damaged slot with a valid one.
  BundleChapter third;
  ASSERT_TRUE(fixture.WriteSegment(2, Pattern(100, 3), third));
  ASSERT_EQ(fixture.bundle.Commit(1, third), BundleStatus::kOk);
  ASSERT_EQ(fixture.Open(), BundleStatus::kOk);
  EXPECT_EQ(fixture.bundle.Sequence(), 4u);
  record = fixture.bundle.ReadChapter(1);
  ASSERT_TRUE(record.has_value());
  EXPECT_EQ(*record, third);

  // Damage both slots.
  bytes[8192 + 300] ^= 0x01U;
  bytes[12288 + 300] ^= 0x01U;
  EXPECT_EQ(fixture.Open(), BundleStatus::kDamaged);
  EXPECT_FALSE(fixture.bundle.IsOpen());
}

TEST(Bundle, FailsACommitThatCopiesEveryPageIfAReadReturnsWrongBytes) {
  // The slots of a book of 279 documents fill six pages. The first commit after
  // opening copies all six, and computes the new slot's checksum from what it
  // reads. Here, its read of the fourth page returns a wrong byte in the record
  // of chapter 140, which the commit does not change. The byte is part of a
  // count of characters, where any value is valid.
  BundleFixture fixture;
  ASSERT_EQ(fixture.Make(279, 0), BundleStatus::kOk);
  ASSERT_EQ(fixture.Open(), BundleStatus::kOk);
  const std::uint32_t inForce = fixture.bundle.DataBegin() - (2 * 24576);
  const std::uint32_t sequence = fixture.bundle.Sequence();
  BundleChapter record;
  ASSERT_TRUE(fixture.WriteSegment(10, Pattern(700, 10), record));
  fixture.storage.written.clear();
  fixture.storage.spoiledByte = inForce + 20 + (140 * 88) + 48;
  EXPECT_EQ(fixture.bundle.Commit(10, record), BundleStatus::kStoreFailed);
  EXPECT_EQ(fixture.storage.readsSpoiled, 1);
  EXPECT_FALSE(fixture.bundle.IsOpen());
  EXPECT_EQ(SlotPagesWritten(fixture, inForce + 24576), (std::vector<std::size_t>{0, 1, 2, 3, 4}))
      << "it does not write the last page, which would hold a checksum of what it read";

  // Opening again finds the slot in force as it was, without the chapter.
  fixture.storage.spoiledByte.reset();
  ASSERT_EQ(fixture.Open(), BundleStatus::kOk);
  EXPECT_EQ(fixture.bundle.Sequence(), sequence);
  for (const std::size_t chapter : {10U, 140U}) {
    const std::expected<BundleChapter, BundleStatus> read = fixture.bundle.ReadChapter(chapter);
    ASSERT_TRUE(read.has_value());
    EXPECT_EQ(*read, BundleChapter{}) << chapter;
  }
  // Once the reads return the card's bytes, the same commit succeeds.
  ASSERT_TRUE(fixture.WriteSegment(10, Pattern(700, 10), record));
  ASSERT_EQ(fixture.bundle.Commit(10, record), BundleStatus::kOk);
  ASSERT_EQ(fixture.Open(), BundleStatus::kOk);
  EXPECT_EQ(fixture.bundle.Sequence(), sequence + 1);
  const std::expected<BundleChapter, BundleStatus> read = fixture.bundle.ReadChapter(10);
  ASSERT_TRUE(read.has_value());
  EXPECT_EQ(*read, record);
}

TEST(Bundle, FailsACommitOfASlotOfOnePageWithoutWritingItIfAReadReturnsWrongBytes) {
  // The slots of a book of 40 documents are one page long. The test checks a
  // table, which overwrites the page in memory, so that the first commit reads
  // the slot's page from the card. That read returns a wrong byte in a count of
  // characters of chapter 30, and the commit fails before it writes any of the
  // other slot.
  BundleFixture fixture;
  ASSERT_EQ(fixture.Make(40, 0), BundleStatus::kOk);
  ASSERT_EQ(fixture.Open(), BundleStatus::kOk);
  ASSERT_EQ(fixture.bundle.Check(BundleTable::kContents), BundleStatus::kOk);
  const std::uint32_t inForce = fixture.bundle.DataBegin() - (2 * 4096);
  const std::uint32_t sequence = fixture.bundle.Sequence();
  BundleChapter record;
  ASSERT_TRUE(fixture.WriteSegment(10, Pattern(700, 10), record));
  fixture.storage.written.clear();
  fixture.storage.spoiledByte = inForce + 20 + (30 * 88) + 48;
  EXPECT_EQ(fixture.bundle.Commit(10, record), BundleStatus::kStoreFailed);
  // BlockFile reads the whole block that holds chapter 10's record, and so
  // reads the wrong byte once. The commit copies the page from that block.
  EXPECT_EQ(fixture.storage.readsSpoiled, 1);
  EXPECT_FALSE(fixture.bundle.IsOpen());
  EXPECT_EQ(SlotPagesWritten(fixture, inForce + 4096), std::vector<std::size_t>{})
      << "it writes nothing of the other slot";

  // The other slot still matches its checksum: when the test damages the slot
  // in force, opening uses the other slot.
  fixture.storage.spoiledByte.reset();
  Bytes& bytes = fixture.storage.entries.at(kPath).data;
  bytes[inForce + 300] ^= 0x01U;
  ASSERT_EQ(fixture.Open(), BundleStatus::kOk);
  EXPECT_EQ(fixture.bundle.Sequence(), sequence - 1);
}

TEST(Bundle, LeavesASlotThatFailsItsChecksumIfAReadOfAPageThatChangesReturnsWrongBytes) {
  // The second commit since opening copies only the pages that change, and
  // computes the new slot's checksum from the changes. Here, its read of a page
  // returns a wrong byte, so the slot that it writes does not match its
  // checksum. The next opening uses the slot that the first commit wrote.
  BundleFixture fixture;
  ASSERT_EQ(fixture.Make(279, 0), BundleStatus::kOk);
  ASSERT_EQ(fixture.Open(), BundleStatus::kOk);
  BundleChapter first;
  ASSERT_TRUE(fixture.WriteSegment(10, Pattern(700, 10), first));
  ASSERT_EQ(fixture.bundle.Commit(10, first), BundleStatus::kOk);
  const std::uint32_t sequence = fixture.bundle.Sequence();
  // The first commit wrote the second slot. The next commit copies its third
  // page, which holds the records of chapters 94 and 100. The wrong byte is in
  // the count of characters of chapter 94. Any value is valid there, so only
  // the checksum shows the change.
  const std::uint32_t inForce = fixture.bundle.DataBegin() - 24576;
  BundleChapter second;
  ASSERT_TRUE(fixture.WriteSegment(100, Pattern(512, 100), second));
  fixture.storage.spoiledByte = inForce + 20 + (94 * 88) + 28;
  EXPECT_EQ(fixture.bundle.Commit(100, second), BundleStatus::kOk);
  EXPECT_GT(fixture.storage.readsSpoiled, 0);

  fixture.storage.spoiledByte.reset();
  ASSERT_EQ(fixture.Open(), BundleStatus::kOk);
  EXPECT_EQ(fixture.bundle.Sequence(), sequence);
  std::expected<BundleChapter, BundleStatus> read = fixture.bundle.ReadChapter(10);
  ASSERT_TRUE(read.has_value());
  EXPECT_EQ(*read, first);
  for (const std::size_t chapter : {94U, 100U}) {
    read = fixture.bundle.ReadChapter(chapter);
    ASSERT_TRUE(read.has_value());
    EXPECT_EQ(*read, BundleChapter{}) << chapter;
  }
}

TEST(Bundle, DetectsAChangeToAnyByteOfItsHeaderOrOfTheSlotInForce) {
  BundleFixture fixture;
  ASSERT_EQ(fixture.Make(60, 2), BundleStatus::kOk);
  ASSERT_EQ(fixture.Open(), BundleStatus::kOk);
  BundleChapter committed;
  ASSERT_TRUE(fixture.WriteSegment(7, Pattern(700, 1), committed));
  ASSERT_EQ(fixture.bundle.Commit(50, committed), BundleStatus::kOk);
  const std::uint32_t slot =
      fixture.bundle.Table(BundleTable::kContents).offset + fixture.bundle.Table(BundleTable::kContents).bytes;
  const std::uint32_t slots = ((slot + 4095) / 4096) * 4096;
  const std::uint32_t used = 24 + (60 * 88);
  Bytes& bytes = fixture.storage.entries.at(kPath).data;

  // The header page.
  for (std::size_t at = 0; at < 4096; ++at) {
    bytes[at] ^= 0x40U;
    const BundleStatus status = fixture.Open();
    ASSERT_NE(status, BundleStatus::kOk) << at;
    ASSERT_NE(status, BundleStatus::kStoreFailed) << at;
    bytes[at] ^= 0x40U;
  }
  // After one commit, the second slot is in force. If any byte that the slot
  // uses changes, the bundle uses the first slot, which records no chapter.
  for (std::size_t at = 0; at < used; ++at) {
    bytes[slots + 8192 + at] ^= 0x40U;
    ASSERT_EQ(fixture.Open(), BundleStatus::kOk) << at;
    ASSERT_EQ(fixture.bundle.Sequence(), 2u) << at;
    ASSERT_EQ(fixture.bundle.Totals().notImported, 60u) << at;
    bytes[slots + 8192 + at] ^= 0x40U;
  }
  // The checksum does not cover the bytes that the slot does not use.
  bytes[slots + 8192 + used] ^= 0x40U;
  ASSERT_EQ(fixture.Open(), BundleStatus::kOk);
  EXPECT_EQ(fixture.bundle.Sequence(), 3u);
}

TEST(Bundle, ReportsAFileThatIsNotABundleOrIsOfAnotherVersion) {
  BundleFixture fixture;
  fixture.storage.Put(kPath, {});
  EXPECT_EQ(fixture.Open(), BundleStatus::kNotBundle);
  fixture.storage.Put(kPath, Pattern(4095, 3));
  EXPECT_EQ(fixture.Open(), BundleStatus::kNotBundle);
  fixture.storage.Put(kPath, Pattern(50'000, 3));
  EXPECT_EQ(fixture.Open(), BundleStatus::kNotBundle);
  fixture.storage.Put(kPath, Bytes(50'000, 0));
  EXPECT_EQ(fixture.Open(), BundleStatus::kNotBundle) << "the header page of a bundle that is still being made";

  ASSERT_EQ(fixture.Make(5, 0), BundleStatus::kOk);
  Bytes& bytes = fixture.storage.entries.at(kPath).data;
  bytes[4] = static_cast<std::uint8_t>(bn::epub::kBundleFormat - 1);
  EXPECT_EQ(fixture.Open(), BundleStatus::kOtherVersion)
      << "the previous format's version, whatever else the file holds";
  bytes[4] = static_cast<std::uint8_t>(bn::epub::kBundleFormat);
  ASSERT_EQ(fixture.Open(), BundleStatus::kOk);
  // Truncate the file partway through the second slot, and then before the
  // first.
  fixture.bundle.Close();
  fixture.file.Close();
  bytes.resize(16'000);
  EXPECT_EQ(fixture.Open(), BundleStatus::kDamaged);
  fixture.bundle.Close();
  fixture.file.Close();
  bytes.resize(8'000);
  EXPECT_EQ(fixture.Open(), BundleStatus::kDamaged);
  EXPECT_FALSE(fixture.bundle.IsOpen());
  EXPECT_EQ(fixture.bundle.ReadChapter(0), std::unexpected(BundleStatus::kMisused)) << "no record can be read from it";
}

TEST(Bundle, RejectsAHeaderThatPassesItsChecksumButHoldsInvalidValues) {
  // The test changes one number of the header at a time, and corrects the
  // checksum, as a faulty BundleMaker would write it.
  struct Change {
    std::size_t at;
    std::uint32_t add;
    const char* what;
  };
  for (const Change& change : {Change{48, 1, "the first table does not follow the header page"},
                               Change{52, 1, "a table is longer, so the next does not follow it"},
                               Change{28, 1, "more documents than the spine's table has records"},
                               Change{30, 1, "more pictures than their table has records"},
                               Change{100, 1, "a table of paths a byte longer than the book's"},
                               Change{36, 4096, "the slots a page further on"},
                               Change{40, 4096, "slots a page longer than their records want"},
                               Change{44, 512, "segments that do not begin after the slots"}}) {
    BundleFixture fixture;
    ASSERT_EQ(fixture.Make(5, 3), BundleStatus::kOk);
    Bytes& bytes = fixture.storage.entries.at(kPath).data;
    const std::uint32_t value = U32(bytes, change.at) + change.add;
    for (std::size_t i = 0; i < (change.at == 28 || change.at == 30 ? 2u : 4u); ++i) {
      bytes[change.at + i] = static_cast<std::uint8_t>(value >> (8 * i));
    }
    const std::uint32_t checksum = Crc(bytes, 0, 4092);
    for (std::size_t i = 0; i < 4; ++i) {
      bytes[4092 + i] = static_cast<std::uint8_t>(checksum >> (8 * i));
    }
    EXPECT_EQ(fixture.Open(), BundleStatus::kDamaged) << change.what;
  }
}

TEST(Bundle, RejectsASlotThatPassesItsChecksumButHoldsInvalidValues) {
  // The test changes one number of a record at a time, and corrects the slot's
  // checksum. The bundle then uses the other slot.
  struct Change {
    std::size_t at;
    std::uint32_t value;
    const char* what;
  };
  for (const Change& change :
       {Change{0, 6, "a state there is none of"}, Change{4, 16384 + 4096, "a segment past where the segments end"},
        Change{4, 16384 - 512, "a segment among the slots"},
        Change{4, 16384 + 100, "a segment that begins part way through a sector"},
        Change{8, 2000, "a segment that runs past where the segments end"},
        Change{16, 701, "a directory that runs out of its segment"}}) {
    BundleFixture fixture;
    ASSERT_EQ(fixture.Make(5, 3), BundleStatus::kOk);
    ASSERT_EQ(fixture.Open(), BundleStatus::kOk);
    BundleChapter record;
    ASSERT_TRUE(fixture.WriteSegment(2, Pattern(700, 1), record));
    record.directoryOffset = 0;
    ASSERT_EQ(fixture.bundle.Commit(2, record), BundleStatus::kOk);
    Bytes& bytes = fixture.storage.entries.at(kPath).data;
    const std::size_t slot = 12288;
    const std::size_t at = slot + 20 + 176 + change.at;
    for (std::size_t i = 0; i < (change.at == 0 ? 1u : 4u); ++i) {
      bytes[at + i] = static_cast<std::uint8_t>(change.value >> (8 * i));
    }
    const std::uint32_t checksum = Crc(bytes, slot, slot + 460);
    for (std::size_t i = 0; i < 4; ++i) {
      bytes[slot + 460 + i] = static_cast<std::uint8_t>(checksum >> (8 * i));
    }
    ASSERT_EQ(fixture.Open(), BundleStatus::kOk) << change.what;
    EXPECT_EQ(fixture.bundle.Sequence(), 2u) << change.what;
  }
  // The end of the segments, at the start of a slot, is outside the file, is
  // not on a sector boundary, or is before the segments.
  for (const std::uint32_t end : {16384U + 2048U, 16384U + 1000U, 8192U}) {
    BundleFixture fixture;
    ASSERT_EQ(fixture.Make(5, 3), BundleStatus::kOk);
    ASSERT_EQ(fixture.Open(), BundleStatus::kOk);
    BundleChapter record;
    ASSERT_TRUE(fixture.WriteSegment(2, Pattern(700, 1), record));
    ASSERT_EQ(fixture.bundle.Commit(2, record), BundleStatus::kOk);
    Bytes& bytes = fixture.storage.entries.at(kPath).data;
    const std::size_t slot = 12288;
    for (std::size_t i = 0; i < 4; ++i) {
      bytes[slot + 12 + i] = static_cast<std::uint8_t>(end >> (8 * i));
    }
    const std::uint32_t checksum = Crc(bytes, slot, slot + 460);
    for (std::size_t i = 0; i < 4; ++i) {
      bytes[slot + 460 + i] = static_cast<std::uint8_t>(checksum >> (8 * i));
    }
    ASSERT_EQ(fixture.Open(), BundleStatus::kOk) << end;
    EXPECT_EQ(fixture.bundle.Sequence(), 2u) << end;
  }
}

TEST(Bundle, DoesAtMostOnePageOfWorkPerStep) {
  // The slots of a book of 2,014 documents are 44 pages long.
  BundleFixture fixture;
  BundleMaker maker(fixture.page);
  ASSERT_EQ(fixture.file.Open(fixture.storage, kPath, OpenMode::kCreate), StorageStatus::kOk);
  ASSERT_EQ(maker.Begin(fixture.file), BundleStatus::kOk);
  ASSERT_EQ(maker.BeginTable(BundleTable::kStrings), BundleStatus::kOk);
  // After ten bytes of strings, the spine's table begins partway through a page
  // of the file.
  EXPECT_FALSE(maker.FillsPage(4095));
  EXPECT_TRUE(maker.FillsPage(4096));
  ASSERT_EQ(maker.Write(Pattern(10, 1)), BundleStatus::kOk);
  EXPECT_FALSE(maker.FillsPage(4085));
  EXPECT_TRUE(maker.FillsPage(4086));
  ASSERT_EQ(maker.BeginTable(BundleTable::kSpine), BundleStatus::kOk);
  for (std::uint32_t n = 0; n < 2014; ++n) {
    ASSERT_EQ(maker.WriteFile(FileNumber(n, 1)), BundleStatus::kOk);
  }
  ASSERT_EQ(maker.BeginTable(BundleTable::kPictures), BundleStatus::kOk);
  ASSERT_EQ(maker.BeginTable(BundleTable::kContents), BundleStatus::kOk);
  ASSERT_EQ(bn::test::WriteBlankPaths(maker, 2014), BundleStatus::kOk);
  ASSERT_EQ(maker.Finish(BookOf(2014, 0)), BundleStatus::kOk);
  FakeStorage& storage = fixture.storage;
  const auto stepped = [&storage](const auto& step, const char* what) {
    int steps = 0;
    for (bool more = true; more; ++steps) {
      const std::size_t reads = storage.reads.size();
      const int writes = storage.writes;
      const int syncs = storage.syncs;
      more = step();
      EXPECT_LE(storage.reads.size(), reads + 1) << what;
      EXPECT_LE(storage.writes, writes + 1) << what;
      EXPECT_LE(storage.syncs, syncs + 1) << what;
      EXPECT_LE(storage.reads.empty() ? 0u : storage.reads.back().size, 4096u) << what;
      EXPECT_LE(storage.written.empty() ? 0u : storage.written.back().size, 4096u) << what;
    }
    return steps;
  };
  EXPECT_EQ(stepped([&maker] { return maker.Step(); }, "making"), 44 + 44 + 1 + 1)
      << "one page of a slot per step, the header page, the sync";
  ASSERT_EQ(maker.Status(), BundleStatus::kOk);
  fixture.file.Close();

  ASSERT_EQ(fixture.file.Open(fixture.storage, kPath, OpenMode::kUpdate), StorageStatus::kOk);
  Bundle& bundle = fixture.bundle;
  ASSERT_EQ(bundle.BeginOpen(fixture.file), BundleStatus::kOk);
  EXPECT_EQ(stepped([&bundle] { return bundle.Step(); }, "opening"), 1 + 2 + 44)
      << "the header page, the start of each slot, the slot";
  ASSERT_EQ(bundle.Status(), BundleStatus::kOk);

  ASSERT_EQ(bundle.BeginCheck(BundleTable::kSpine), BundleStatus::kOk);
  EXPECT_EQ(stepped([&bundle] { return bundle.Step(); }, "checking"), 12)
      << "48,336 bytes from ten bytes into a page: to the end of that page, then one page of the file per step";
  ASSERT_EQ(bundle.Status(), BundleStatus::kOk);

  BundleChapter record;
  ASSERT_TRUE(fixture.WriteSegment(1, Pattern(700, 1), record));
  ASSERT_EQ(bundle.BeginCommit(2013, record), BundleStatus::kOk);
  EXPECT_EQ(stepped([&bundle] { return bundle.Step(); }, "committing"), 1 + 1 + 44 + 1)
      << "the segment's sector padded, a sync, the slot, a sync";
  ASSERT_EQ(bundle.Status(), BundleStatus::kOk);
  BundleChapter second;
  ASSERT_TRUE(fixture.WriteSegment(2, Pattern(900, 2), second));
  ASSERT_EQ(bundle.BeginCommit(1000, second), BundleStatus::kOk);
  EXPECT_EQ(stepped([&bundle] { return bundle.Step(); }, "committing again"), 1 + 1 + 3 + 1)
      << "the segment's sector padded, a sync, the pages that change, a sync: the first, chapter 1,000's, and the "
         "last, which holds chapter 2,013's record and the checksum";
  ASSERT_EQ(bundle.Status(), BundleStatus::kOk);
  ASSERT_EQ(fixture.Open(), BundleStatus::kOk);
  std::expected<BundleChapter, BundleStatus> got = fixture.bundle.ReadChapter(2013);
  ASSERT_TRUE(got.has_value());
  EXPECT_EQ(*got, record);
  got = fixture.bundle.ReadChapter(1000);
  ASSERT_TRUE(got.has_value());
  EXPECT_EQ(*got, second);
}

TEST(Bundle, RejectsRequestsWhileWorkIsInProgressOrWhenNotOpen) {
  BundleFixture fixture;
  ASSERT_EQ(fixture.Make(100, 2), BundleStatus::kOk);
  ASSERT_EQ(fixture.Open(), BundleStatus::kOk);
  BundleChapter record;
  ASSERT_TRUE(fixture.WriteSegment(1, Pattern(700, 1), record));
  ASSERT_EQ(fixture.bundle.BeginCommit(3, record), BundleStatus::kOk);
  ASSERT_TRUE(fixture.bundle.Step());
  std::array<std::uint8_t, 4> some{};
  EXPECT_EQ(fixture.bundle.ReadSpine(0), std::unexpected(BundleStatus::kMisused));
  EXPECT_EQ(fixture.bundle.ReadPicture(0), std::unexpected(BundleStatus::kMisused));
  EXPECT_EQ(fixture.bundle.ReadChapter(0), std::unexpected(BundleStatus::kMisused));
  EXPECT_EQ(fixture.bundle.ReadTable(BundleTable::kStrings, 0, some), BundleStatus::kMisused);
  EXPECT_EQ(fixture.bundle.BeginCheck(BundleTable::kSpine), BundleStatus::kMisused);
  EXPECT_EQ(fixture.bundle.BeginCommit(4, BundleChapter{}), BundleStatus::kMisused);
  EXPECT_EQ(fixture.bundle.Status(), BundleStatus::kOk) << "and the work goes on";
  while (fixture.bundle.Step()) {
  }
  EXPECT_EQ(fixture.bundle.Status(), BundleStatus::kOk);
  EXPECT_EQ(fixture.bundle.ReadChapter(3), record);

  // A bundle that is not open, or that has less than a page of memory, returns
  // kMisused.
  Bundle closed(fixture.page);
  EXPECT_EQ(closed.ReadChapter(0), std::unexpected(BundleStatus::kMisused));
  EXPECT_EQ(closed.BeginCheck(BundleTable::kSpine), BundleStatus::kMisused);
  EXPECT_EQ(closed.BeginCommit(0, BundleChapter{}), BundleStatus::kMisused);
  EXPECT_FALSE(closed.Step());
  std::array<std::uint8_t, 512> small{};
  Bundle cramped(small);
  EXPECT_EQ(cramped.Open(fixture.file), BundleStatus::kMisused);
  BundleMaker crampedMaker(small);
  EXPECT_EQ(crampedMaker.Begin(fixture.file), BundleStatus::kMisused);
}

TEST(Bundle, MatchesOnlyTheEpubItWasMadeFrom) {
  BundleFixture fixture;
  ASSERT_EQ(fixture.Make(5, 0), BundleStatus::kOk);
  EXPECT_FALSE(fixture.bundle.IsOf(1'234'567, 0x5B7A1234, 0xD1EC7000)) << "not open";
  ASSERT_EQ(fixture.Open(), BundleStatus::kOk);
  EXPECT_TRUE(fixture.bundle.IsOf(1'234'567, 0x5B7A1234, 0xD1EC7000));
  EXPECT_FALSE(fixture.bundle.IsOf(1'234'568, 0x5B7A1234, 0xD1EC7000)) << "another size";
  EXPECT_FALSE(fixture.bundle.IsOf(1'234'567, 0x5B7A1235, 0xD1EC7000)) << "written since";
  EXPECT_FALSE(fixture.bundle.IsOf(1'234'567, 0x5B7A1234, 0xD1EC7001)) << "another directory";
}

TEST(Bundle, EndsInAStatusWhenStorageFails) {
  // Every read fails, beginning at one of the four steps of opening.
  for (int failAt = 0; failAt < 4; ++failAt) {
    BundleFixture fixture;
    ASSERT_EQ(fixture.Make(5, 0), BundleStatus::kOk);
    ASSERT_EQ(fixture.file.Open(fixture.storage, kPath, OpenMode::kUpdate), StorageStatus::kOk);
    ASSERT_EQ(fixture.bundle.BeginOpen(fixture.file), BundleStatus::kOk);
    for (int step = 0; step < failAt; ++step) {
      ASSERT_TRUE(fixture.bundle.Step());
    }
    fixture.storage.failReads = true;
    while (fixture.bundle.Step()) {
    }
    EXPECT_EQ(fixture.bundle.Status(), BundleStatus::kStoreFailed) << failAt;
    EXPECT_FALSE(fixture.bundle.IsOpen());
  }
  // Every write or every sync of a commit fails. The commit closes the bundle,
  // and another opening finds what the card holds.
  for (const int fault : {0, 1}) {
    BundleFixture fixture;
    ASSERT_EQ(fixture.Make(5, 0), BundleStatus::kOk);
    ASSERT_EQ(fixture.Open(), BundleStatus::kOk);
    BundleChapter record;
    ASSERT_TRUE(fixture.WriteSegment(1, Pattern(700, 1), record));
    fixture.storage.failWrites = fault == 0 ? StorageStatus::kNoSpace : StorageStatus::kOk;
    fixture.storage.failSyncs = fault == 1;
    EXPECT_EQ(fixture.bundle.Commit(1, record), BundleStatus::kStoreFailed) << fault;
    EXPECT_FALSE(fixture.bundle.IsOpen());
    fixture.storage.failWrites = StorageStatus::kOk;
    fixture.storage.failSyncs = false;
    ASSERT_EQ(fixture.Open(), BundleStatus::kOk);
    EXPECT_EQ(fixture.bundle.Totals().notImported, 5u);
  }
  // Every read, write, or sync fails, beginning at a given step of a commit.
  // The failed commit closes the bundle, and the card still holds every chapter
  // committed earlier.
  for (const int fault : {0, 1, 2}) {
    for (int stepsBefore = 0;; ++stepsBefore) {
      BundleFixture fixture;
      ASSERT_EQ(fixture.Make(100, 0), BundleStatus::kOk);
      ASSERT_EQ(fixture.Open(), BundleStatus::kOk);
      BundleChapter earlier;
      ASSERT_TRUE(fixture.WriteSegment(1, Pattern(300, 1), earlier));
      ASSERT_EQ(fixture.bundle.Commit(7, earlier), BundleStatus::kOk);
      BundleChapter record;
      ASSERT_TRUE(fixture.WriteSegment(2, Pattern(700, 2), record));
      ASSERT_EQ(fixture.bundle.BeginCommit(50, record), BundleStatus::kOk);
      bool more = true;
      for (int step = 0; step < stepsBefore && more; ++step) {
        more = fixture.bundle.Step();
      }
      if (!more) {
        EXPECT_EQ(stepsBefore, 1 + 1 + 3 + 1) << "the segment padded and synced, three pages of slot, a sync";
        break;
      }
      fixture.storage.failReads = fault == 0;
      fixture.storage.failWrites = fault == 1 ? StorageStatus::kNoSpace : StorageStatus::kOk;
      fixture.storage.failSyncs = fault == 2;
      while (fixture.bundle.Step()) {
      }
      // The commit fails only if one of its remaining steps uses the operation
      // that fails.
      const bool failed = fixture.bundle.Status() != BundleStatus::kOk;
      EXPECT_TRUE(fixture.bundle.Status() == BundleStatus::kOk ||
                  fixture.bundle.Status() == BundleStatus::kStoreFailed);
      EXPECT_EQ(fixture.bundle.IsOpen(), !failed) << fault << " after " << stepsBefore << " steps";
      fixture.storage.failReads = false;
      fixture.storage.failWrites = StorageStatus::kOk;
      fixture.storage.failSyncs = false;
      ASSERT_EQ(fixture.Open(), BundleStatus::kOk) << fault << " after " << stepsBefore << " steps";
      std::expected<BundleChapter, BundleStatus> got = fixture.bundle.ReadChapter(7);
      ASSERT_TRUE(got.has_value());
      EXPECT_EQ(*got, earlier) << fault << " after " << stepsBefore << " steps";
      got = fixture.bundle.ReadChapter(50);
      ASSERT_TRUE(got.has_value());
      EXPECT_TRUE(*got == BundleChapter{} || *got == record);
      if (!failed) {
        EXPECT_EQ(*got, record);
      }
    }
  }
  // A sync or a write fails while the BundleMaker makes the bundle.
  BundleFixture fixture;
  fixture.storage.failSyncs = true;
  EXPECT_EQ(fixture.Make(5, 0), BundleStatus::kStoreFailed);
  fixture.storage.failSyncs = false;
  fixture.storage.failWrites = StorageStatus::kNoSpace;
  EXPECT_EQ(fixture.Make(5, 0), BundleStatus::kStoreFailed);
}

TEST(BundleMaker, RequiresItsTablesInOrderAndARecordForEveryFile) {
  BundleFixture fixture;
  ASSERT_EQ(fixture.file.Open(fixture.storage, kPath, OpenMode::kCreate), StorageStatus::kOk);
  BundleMaker maker(fixture.page);
  EXPECT_EQ(maker.BeginTable(BundleTable::kStrings), BundleStatus::kMisused) << "nothing begun";
  EXPECT_EQ(maker.Finish(BookOf(2, 1)), BundleStatus::kMisused);
  EXPECT_FALSE(maker.Step());
  ASSERT_EQ(maker.Begin(fixture.file), BundleStatus::kOk);
  EXPECT_EQ(maker.Write(Pattern(4, 1)), BundleStatus::kMisused) << "no table begun";
  EXPECT_EQ(maker.BeginTable(BundleTable::kSpine), BundleStatus::kMisused) << "the strings come first";
  EXPECT_TRUE(fixture.OnCard().empty());
  ASSERT_EQ(maker.BeginTable(BundleTable::kStrings), BundleStatus::kOk);
  EXPECT_EQ(fixture.OnCard(), Bytes(bn::epub::kBundlePageBytes, 0));
  EXPECT_EQ(maker.BeginTable(BundleTable::kStrings), BundleStatus::kMisused) << "once each";
  ASSERT_EQ(maker.BeginTable(BundleTable::kSpine), BundleStatus::kOk);
  ASSERT_EQ(maker.WriteFile(FileNumber(0, 1)), BundleStatus::kOk);
  ASSERT_EQ(maker.BeginTable(BundleTable::kPictures), BundleStatus::kOk);
  ASSERT_EQ(maker.WriteFile(FileNumber(0, 4)), BundleStatus::kOk);
  EXPECT_EQ(maker.Finish(BookOf(2, 1)), BundleStatus::kMisused) << "the contents table is not begun";
  ASSERT_EQ(maker.BeginTable(BundleTable::kContents), BundleStatus::kOk);
  EXPECT_EQ(maker.Finish(BookOf(1, 1)), BundleStatus::kMisused) << "the paths table is not begun";
  ASSERT_EQ(maker.BeginTable(BundleTable::kPaths), BundleStatus::kOk);
  ASSERT_EQ(maker.Write(Pattern(12, 1)), BundleStatus::kOk);
  EXPECT_EQ(maker.Finish(BookOf(1, 1)), BundleStatus::kMisused) << "the hashes, without the byte of bits";
  EXPECT_EQ(maker.Finish(BookOf(2, 1)), BundleStatus::kMisused) << "one document's record where the book has two";
  EXPECT_EQ(maker.Finish(BookOf(1, 2)), BundleStatus::kMisused) << "and one picture's where it has two";
  EXPECT_FALSE(maker.Step());

  // The file must be empty.
  fixture.file.Close();
  fixture.storage.Put(kPath, Pattern(10, 1));
  ASSERT_EQ(fixture.file.Open(fixture.storage, kPath, OpenMode::kUpdate), StorageStatus::kOk);
  EXPECT_EQ(maker.Begin(fixture.file), BundleStatus::kMisused);
}

TEST(BundleMaker, LeavesNoBundleUntilItWritesTheHeaderPage) {
  // The test stops the BundleMaker after each number of steps, and closes the
  // file. The BundleMaker writes the header page after everything else, and
  // then syncs, so a file without the header page is not a bundle.
  for (int steps = 0;; ++steps) {
    BundleFixture fixture;
    BundleMaker maker(fixture.page);
    ASSERT_EQ(fixture.file.Open(fixture.storage, kPath, OpenMode::kCreate), StorageStatus::kOk);
    ASSERT_EQ(maker.Begin(fixture.file), BundleStatus::kOk);
    ASSERT_EQ(maker.BeginTable(BundleTable::kStrings), BundleStatus::kOk);
    ASSERT_EQ(maker.BeginTable(BundleTable::kSpine), BundleStatus::kOk);
    for (std::uint32_t n = 0; n < 100; ++n) {
      ASSERT_EQ(maker.WriteFile(FileNumber(n, 1)), BundleStatus::kOk);
    }
    ASSERT_EQ(maker.BeginTable(BundleTable::kPictures), BundleStatus::kOk);
    ASSERT_EQ(maker.BeginTable(BundleTable::kContents), BundleStatus::kOk);
    ASSERT_EQ(bn::test::WriteBlankPaths(maker, 100), BundleStatus::kOk);
    ASSERT_EQ(maker.Finish(BookOf(100, 0)), BundleStatus::kOk);
    bool more = true;
    for (int step = 0; step < steps && more; ++step) {
      more = maker.Step();
    }
    fixture.file.Close();
    const BundleStatus status = fixture.Open();
    if (!more) {
      EXPECT_EQ(status, BundleStatus::kOk);
      EXPECT_EQ(steps, 3 + 3 + 1 + 1) << "two slots of three pages, the header page, the sync";
      break;
    }
    // After seven steps, only the sync remains. The power does not fail here,
    // so the card holds all of the bundle.
    EXPECT_EQ(status, steps == 7 ? BundleStatus::kOk : BundleStatus::kNotBundle) << steps;
  }
}

// ---- Power failures ----

// Records the work of MakeAndCommit() before the power failed. From it, the
// test knows what the bundle must hold after the power returns.
struct Told {
  bool made = false;                                            // Whether the BundleMaker finished the bundle.
  std::map<std::size_t, BundleChapter> committed;               // The record of each chapter whose commit returned kOk.
  std::map<std::uint32_t, Bytes> segments;                      // Every completely written segment, by its offset.
  std::optional<std::pair<std::size_t, BundleChapter>> inHand;  // The commit that the power failure interrupted.
};

// Makes a bundle and commits chapters to it until storage fails, which here
// means that the power has failed.
void MakeAndCommit(BundleFixture& fixture, std::uint16_t documents, Told& told) {
  if (fixture.Make(documents, 2) != BundleStatus::kOk) {
    return;
  }
  told.made = true;
  if (fixture.Open() != BundleStatus::kOk) {
    return;
  }
  // The chapters are in no particular order. One of them has two commits, and
  // one has no segment. The segments end on a sector boundary or within a
  // sector, and one spans several sectors.
  //
  // If the book has more than 46 documents, a slot has several pages, and the
  // record of chapter 46 spans two of them. The commits after the first then
  // write only the pages that change: some write every page of the slot, and
  // some skip its middle page.
  const std::size_t across = documents > 46 ? 46 : 0;
  const std::array<std::pair<std::size_t, std::size_t>, 6> chapters = {
      {{2, 700}, {across, 512}, {documents - 1U, 3000}, {2, 100}, {1, 0}, {(documents / 2U) + 1, 1}}};
  std::uint32_t n = 0;
  for (const auto& [chapter, bytes] : chapters) {
    BundleChapter record;
    if (bytes == 0) {
      record.state = ChapterState::kNotDocument;
    } else {
      Bytes segment = Pattern(bytes, 100 + n);
      const std::uint32_t at = fixture.bundle.DataEnd();
      if (!fixture.WriteSegment(n, segment, record)) {
        return;
      }
      told.segments[at] = std::move(segment);
    }
    told.inHand = {chapter, record};
    if (fixture.bundle.Commit(chapter, record) != BundleStatus::kOk) {
      return;
    }
    told.committed[chapter] = record;
    told.inHand.reset();
    ++n;
  }
}

TEST(Bundle, LosesNoCommittedChapterWheneverThePowerFails) {
  struct Torn {
    std::size_t bytes;
    bool spoils;
  };
  // The card stores this many bytes of the write that the power failure
  // interrupts. If `spoils` is true, it also stores garbage in the rest of the
  // sectors that it was writing.
  const std::array<Torn, 8> torn = {
      {{0, false}, {1, false}, {511, false}, {512, false}, {513, false}, {4095, false}, {0, true}, {600, true}}};
  int runs = 0;
  int opened = 0;
  int notOpened = 0;
  for (const std::uint16_t documents : {std::uint16_t{5}, std::uint16_t{100}}) {
    // The number of changes that a complete run makes to the card.
    int all = 0;
    {
      BundleFixture fixture;
      Told told;
      MakeAndCommit(fixture, documents, told);
      ASSERT_EQ(told.committed.size(), 5u);
      all = fixture.storage.changes;
    }
    for (const FakeStorage::Unsynced unsynced : {FakeStorage::Unsynced::kLost, FakeStorage::Unsynced::kKept,
                                                 FakeStorage::Unsynced::kInPlace, FakeStorage::Unsynced::kLastOnly}) {
      for (int after = 0; after < all; ++after) {
        for (const Torn& tear : torn) {
          // The longer book tests slots of several pages. To save time, it uses
          // only some of the interrupted writes.
          if (documents == 100 && tear.bytes != 0 && tear.bytes != 513 && tear.bytes != 600) {
            continue;
          }
          const std::string what = "documents " + std::to_string(documents) + ", unsynced " +
                                   std::to_string(int{std::to_underlying(unsynced)}) + ", the power going after " +
                                   std::to_string(after) + " changes, torn " + std::to_string(tear.bytes) +
                                   (tear.spoils ? " and spoiling" : "");
          BundleFixture fixture;
          fixture.storage.changesUntilPowerOff = after;
          fixture.storage.unsynced = unsynced;
          fixture.storage.tornBytes = tear.bytes;
          fixture.storage.tornSpoilsSectors = tear.spoils;
          Told told;
          MakeAndCommit(fixture, documents, told);
          ASSERT_FALSE(fixture.storage.powered) << what;
          ++runs;

          fixture.storage.PowerOn();
          ASSERT_EQ(fixture.storage.Start(), StorageStatus::kOk);
          fixture.bundle.Close();
          fixture.file.Close();
          if (!fixture.storage.Has(kPath)) {
            ASSERT_FALSE(told.made) << what;
            continue;
          }
          const BundleStatus status = fixture.Open();
          if (status != BundleStatus::kOk) {
            // Opening may fail only if the BundleMaker had not finished.
            ASSERT_FALSE(told.made) << what << ": " << bn::epub::BundleStatusName(status);
            ASSERT_TRUE(status == BundleStatus::kNotBundle || status == BundleStatus::kDamaged) << what;
            ++notOpened;
            continue;
          }
          ++opened;
          // Every chapter must have the record of its last complete commit, or
          // of the interrupted commit. If the record has a segment, the card
          // must hold all of the segment.
          const Bytes& bytes = fixture.OnCard();
          for (std::size_t chapter = 0; chapter < documents; ++chapter) {
            const std::expected<BundleChapter, BundleStatus> record = fixture.bundle.ReadChapter(chapter);
            ASSERT_TRUE(record.has_value()) << what;
            const BundleChapter kept = told.committed.contains(chapter) ? told.committed[chapter] : BundleChapter{};
            const bool asInHand =
                told.inHand.has_value() && told.inHand->first == chapter && *record == told.inHand->second;
            ASSERT_TRUE(*record == kept || asInHand) << what << ", chapter " << chapter;
            if (record->segmentBytes != 0) {
              ASSERT_LE(record->segmentOffset + record->segmentBytes, fixture.bundle.DataEnd()) << what;
              ASSERT_LE(fixture.bundle.DataEnd(), bytes.size()) << what;
              ASSERT_TRUE(told.segments.contains(record->segmentOffset)) << what;
              ASSERT_EQ(Bytes(bytes.begin() + record->segmentOffset,
                              bytes.begin() + record->segmentOffset + record->segmentBytes),
                        told.segments[record->segmentOffset])
                  << what << ", chapter " << chapter;
            }
          }
          ASSERT_EQ(fixture.bundle.DataEnd() % 512, 0u) << what;
          for (const BundleTable table : {BundleTable::kStrings, BundleTable::kSpine, BundleTable::kPictures,
                                          BundleTable::kContents, BundleTable::kPaths}) {
            ASSERT_EQ(fixture.bundle.Check(table), BundleStatus::kOk) << what;
          }

          // The bundle must accept more chapters. The first segment overwrites
          // whatever the power failure left past the end of the segments. The
          // second commit writes only the pages that change.
          BundleChapter more;
          const Bytes segment = Pattern(900, 77);
          const std::uint32_t at = fixture.bundle.DataEnd();
          ASSERT_TRUE(fixture.WriteSegment(50, segment, more)) << what;
          ASSERT_EQ(fixture.bundle.Commit(4, more), BundleStatus::kOk) << what;
          const std::size_t other = documents - 2U;
          BundleChapter refused;
          refused.state = ChapterState::kRefused;
          refused.reason = 3;
          ASSERT_EQ(fixture.bundle.Commit(other, refused), BundleStatus::kOk) << what;
          ASSERT_EQ(fixture.Open(), BundleStatus::kOk) << what;
          std::expected<BundleChapter, BundleStatus> record = fixture.bundle.ReadChapter(4);
          ASSERT_TRUE(record.has_value()) << what;
          ASSERT_EQ(*record, more) << what;
          record = fixture.bundle.ReadChapter(other);
          ASSERT_TRUE(record.has_value()) << what;
          ASSERT_EQ(*record, refused) << what;
          ASSERT_EQ(Bytes(fixture.OnCard().begin() + at, fixture.OnCard().begin() + at + 900), segment) << what;
          for (const auto& [chapter, kept] : told.committed) {
            if (chapter == 4 || chapter == other || (told.inHand.has_value() && told.inHand->first == chapter)) {
              continue;
            }
            record = fixture.bundle.ReadChapter(chapter);
            ASSERT_TRUE(record.has_value()) << what;
            ASSERT_EQ(*record, kept) << what << ", chapter " << chapter << " after another was committed";
          }
        }
      }
    }
  }
  // Both outcomes must occur often, or the test shows little.
  EXPECT_GT(runs, 1'000);
  EXPECT_GT(opened, 500);
  EXPECT_GT(notOpened, 50);
}

TEST(Bundle, RecordsNoChapterWhoseSegmentTheCardMayNotHave) {
  // In the case to test, the power first fails after a commit synced a segment,
  // but before a slot records the chapter. The segment's bytes are then past
  // the end of the segments. The test writes another segment over them, and the
  // power fails again. This time, the card keeps only the last write since the
  // last sync. If a slot records the chapter, the card must hold the second
  // segment. For this reason, a commit syncs the segment before it writes the
  // slot.
  int leftOver = 0;
  int recorded = 0;
  for (int first = 0; first < 12; ++first) {
    for (int second = 0; second < 12; ++second) {
      BundleFixture fixture;
      ASSERT_EQ(fixture.Make(3, 0), BundleStatus::kOk);
      ASSERT_EQ(fixture.Open(), BundleStatus::kOk);
      const std::uint32_t at = fixture.bundle.DataEnd();
      BundleChapter record;
      fixture.storage.changesUntilPowerOff = first;
      if (fixture.WriteSegment(1, Pattern(700, 1), record)) {
        (void)fixture.bundle.Commit(0, record);
      }
      if (fixture.storage.powered) {
        continue;  // The commit finished before the power failed.
      }
      fixture.storage.PowerOn();
      ASSERT_EQ(fixture.storage.Start(), StorageStatus::kOk);
      ASSERT_EQ(fixture.Open(), BundleStatus::kOk);
      std::expected<BundleChapter, BundleStatus> got = fixture.bundle.ReadChapter(0);
      ASSERT_TRUE(got.has_value());
      if (*got != BundleChapter{} || fixture.OnCard().size() < at + 700) {
        continue;  // The slot records the chapter, or the card does not hold the whole segment.
      }
      leftOver += second == 0 ? 1 : 0;

      const Bytes now = Pattern(700, 2);
      fixture.storage.unsynced = FakeStorage::Unsynced::kLastOnly;
      fixture.storage.changesUntilPowerOff = second;
      if (fixture.WriteSegment(2, now, record)) {
        (void)fixture.bundle.Commit(0, record);
      }
      if (fixture.storage.powered) {
        continue;
      }
      fixture.storage.PowerOn();
      ASSERT_EQ(fixture.storage.Start(), StorageStatus::kOk);
      ASSERT_EQ(fixture.Open(), BundleStatus::kOk);
      got = fixture.bundle.ReadChapter(0);
      ASSERT_TRUE(got.has_value());
      if (*got == BundleChapter{}) {
        continue;
      }
      ++recorded;
      ASSERT_EQ(*got, record) << first << " " << second;
      ASSERT_EQ(Part(fixture.OnCard(), at, 700), now)
          << "a chapter is recorded with another segment's bytes: the power failed after " << first
          << " changes and then " << second;
    }
  }
  EXPECT_GT(leftOver, 0) << "the first cut never left a segment unrecorded";
  EXPECT_GT(recorded, 0) << "the second never left the chapter recorded";
}

}  // namespace
