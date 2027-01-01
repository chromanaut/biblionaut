#include "books/library_index.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "books/book_progress.h"
#include "books/epub_cover.h"
#include "books/listed_book.h"
#include "books/reading_order.h"
#include "books/workspace.h"
#include "core/slot_file.h"
#include "core/storage.h"
#include "epub/book_bundle.h"
#include "epub/package.h"
#include "epub/zip.h"
#include "reader/workspace_sizes.h"
#include "storage_fakes.h"

namespace {

using bn::core::StorageStatus;
using bn::reader::BookProgress;
using bn::reader::BookRow;
using bn::reader::EpubCover;
using bn::reader::EpubStamp;
using bn::reader::LibraryIndex;
using bn::reader::LibraryRecord;
using bn::reader::ListedBook;
using bn::reader::LoadLibraryRecord;
using bn::reader::StoreLibraryRecord;
using Share = BookProgress::Share;
using Bytes = std::vector<std::uint8_t>;

const std::string kFile(LibraryIndex::kPath);
constexpr std::size_t kRecord = bn::core::kSlotBytes;

struct Card {
  Card() { EXPECT_EQ(storage.Start(), StorageStatus::kOk); }

  bn::test::FakeStorage storage;
  LibraryIndex index{storage};
  // The size and the time of each EPUB. Both are 0 unless a test sets them.
  std::map<std::string, EpubStamp> epubs;
  std::vector<ListedBook> books;

  // Begins reading the rows of these books.
  void Begin(const std::vector<std::string>& names) {
    books.clear();
    for (const std::string& name : names) {
      books.push_back({.name = name, .epub = epubs[name]});
    }
    index.BeginRead(books);
  }
  // Reads the rows of these books and the rest of the file. Returns the number
  // of steps.
  std::size_t Read(const std::vector<std::string>& names) {
    Begin(names);
    std::size_t steps = 1;
    while (index.ReadStep()) {
      ++steps;
    }
    return steps;
  }
  BookRow Row(const std::string& book) {
    Read({book});
    return index.Rows()[0];
  }
  // Simulates a reader who leaves `book` for the library.
  StorageStatus Leave(const std::string& book, std::string_view title, std::optional<Share> share,
                      std::string_view author = "An Author") {
    index.SetOpen(
        {.name = book, .epub = epubs[book], .row = {.known = true, .title = title, .author = author, .share = share}});
    Read({book});
    return index.Save();
  }
  // Simulates a later visit to the library, with no book open.
  void Forget() {
    index.ForgetOpen();
    index.Release();
  }
  std::size_t Records() const { return storage.Has(kFile) ? storage.Contents(kFile).size() / kRecord : 0; }
};

TEST(LibraryIndex, ShowsWhatWasKnownOfABookWhenItWasLeft) {
  Card card;
  ASSERT_EQ(card.Leave("whale.epub", "Moby-Dick", Share{.percent = 42, .exact = false}, "Herman Melville"),
            StorageStatus::kOk);
  card.Forget();

  const BookRow row = card.Row("whale.epub");
  EXPECT_TRUE(row.known);
  EXPECT_EQ(row.title, "Moby-Dick");
  EXPECT_EQ(row.author, "Herman Melville");
  EXPECT_EQ(row.share, (Share{.percent = 42, .exact = false}));
}

TEST(LibraryIndex, TellsTheOrderWhenEachBookWasRead) {
  Card card;
  card.epubs = {{"a.epub", {.bytes = 10}}, {"b.epub", {.bytes = 20}}, {"new.epub", {.bytes = 30}}};
  bn::reader::ReadingOrder order;
  const auto read = [&card, &order] {
    order.Begin({});
    card.index.BeginOrder(order);
    std::size_t steps = 1;
    while (card.index.ReadStep()) {
      ++steps;
    }
    return steps;
  };
  read();
  EXPECT_EQ(order.Count(), 0U) << "the card has no index yet";
  ASSERT_EQ(card.Leave("a.epub", "A", std::nullopt), StorageStatus::kOk);
  ASSERT_EQ(card.Leave("b.epub", "B", std::nullopt), StorageStatus::kOk);
  card.Read({"new.epub"});
  ASSERT_EQ(card.index.Add({.name = "new.epub", .epub = {.bytes = 30}, .row = {.title = "New"}}), StorageStatus::kOk);

  // BeginOrder() begins another pass, although one has already ended.
  EXPECT_EQ(read(), 1U);
  EXPECT_EQ(order.Count(), 2U) << "a book never opened is not among them";
  EXPECT_LT(order.ReadOf("a.epub", 10), order.ReadOf("b.epub", 20));
  EXPECT_GT(order.ReadOf("a.epub", 10), 0U);
  EXPECT_EQ(order.ReadOf("new.epub", 30), 0U);

  // After the pass, each row costs one read.
  card.index.ForgetOpen();
  read();
  card.storage.reads.clear();
  card.Read({"a.epub", "b.epub"});
  EXPECT_EQ(card.storage.reads.size(), 2U);
  EXPECT_EQ(card.index.Rows()[1].title, "B");
  EXPECT_EQ(order.Count(), 2U);
  ASSERT_EQ(card.Leave("a.epub", "A", std::nullopt), StorageStatus::kOk);
  EXPECT_LT(order.ReadOf("a.epub", 10), order.ReadOf("b.epub", 20));
  read();
  EXPECT_GT(order.ReadOf("a.epub", 10), order.ReadOf("b.epub", 20));
  EXPECT_EQ(card.storage.OpenCount(), 0);
}

TEST(LibraryIndex, KnowsNothingOfABookThatWasNeverOpened) {
  Card card;
  EXPECT_FALSE(card.Row("new.epub").known);  // The card has no index yet.
  EXPECT_TRUE(card.index.Rows()[0].isNew);
  EXPECT_FALSE(card.storage.Has(kFile));  // Reading does not make one.
  ASSERT_EQ(card.Leave("whale.epub", "Moby-Dick", std::nullopt), StorageStatus::kOk);
  card.Forget();
  EXPECT_FALSE(card.Row("new.epub").known);
}

TEST(LibraryIndex, ShowsTheOpenBookBeforeItIsSaved) {
  Card card;
  card.index.SetOpen({.name = "whale.epub",
                      .row = {.known = true, .title = "Moby-Dick", .share = Share{.percent = 7, .exact = true}}});
  EXPECT_EQ(card.Row("whale.epub").share, (Share{.percent = 7, .exact = true}));
  EXPECT_TRUE(card.index.SaveDue());
}

TEST(LibraryIndex, ShowsWhichPartOfTheOpenBookTheReaderIsInUntilTheBookIsClosed) {
  Card card;
  const auto open = [&card](std::string_view part) {
    card.index.SetOpen({.name = "whale.epub", .row = {.known = true, .title = "Moby-Dick"}}, part);
  };
  EXPECT_EQ(card.index.OpenPart(), "");
  card.Read({"emma.epub"});
  EXPECT_EQ(card.index.OpenPart(), "");
  open("Loomings");
  EXPECT_EQ(card.index.OpenPart(), "Loomings");
  card.Read({"emma.epub", "whale.epub"});
  EXPECT_EQ(card.index.OpenPart(), "Loomings");
  // One byte, followed by characters of two bytes, puts the limit in the middle
  // of a character.
  std::string title = "a";
  for (std::size_t at = 0; at < bn::reader::kLibraryPartBytes; at += 2) {
    title += "\xC3\xA9";
  }
  open(title);
  EXPECT_EQ(card.index.OpenPart(), title.substr(0, bn::reader::kLibraryPartBytes - 1));
  open("");
  EXPECT_EQ(card.index.OpenPart(), "");
  open("Loomings");
  card.index.ForgetOpen();
  EXPECT_EQ(card.index.OpenPart(), "");
  open("Loomings");
  card.index.Release();
  EXPECT_EQ(card.index.OpenPart(), "");
}

TEST(LibraryIndex, KeepsOneRecordForABookHoweverOftenItIsLeft) {
  Card card;
  ASSERT_EQ(card.Leave("a.epub", "A", Share{.percent = 1, .exact = true}), StorageStatus::kOk);
  ASSERT_EQ(card.Leave("b.epub", "B", Share{.percent = 2, .exact = true}), StorageStatus::kOk);
  ASSERT_EQ(card.Leave("a.epub", "A", Share{.percent = 3, .exact = true}), StorageStatus::kOk);
  card.Forget();
  EXPECT_EQ(card.Records(), 2U);
  EXPECT_EQ(card.Row("a.epub").share, (Share{.percent = 3, .exact = true}));
  EXPECT_EQ(card.Row("b.epub").share, (Share{.percent = 2, .exact = true}));
}

TEST(LibraryIndex, WritesNothingWhereNothingHasChanged) {
  Card card;
  ASSERT_EQ(card.Leave("a.epub", "A", Share{.percent = 1, .exact = true}), StorageStatus::kOk);
  const Bytes before = card.storage.Contents(kFile);
  card.index.SetOpen(
      {.name = "a.epub",
       .row = {.known = true, .title = "A", .author = "An Author", .share = Share{.percent = 1, .exact = true}}});
  card.Read({"a.epub"});
  EXPECT_FALSE(card.index.SaveDue());
  EXPECT_EQ(card.storage.Contents(kFile), before);
}

TEST(LibraryIndex, GivesTheBookLeftLastTheLatestNumber) {
  Card card;
  for (const char* book : {"a.epub", "b.epub", "a.epub"}) {
    ASSERT_EQ(card.Leave(book, book, std::nullopt), StorageStatus::kOk);
  }
  std::array<std::uint32_t, 2> read{};
  for (std::size_t at = 0; at < read.size(); ++at) {
    LibraryRecord record;
    const std::span<const std::uint8_t> file(card.storage.Contents(kFile));
    ASSERT_TRUE(LoadLibraryRecord(bn::core::ConstSlot(file.subspan(at * kRecord, kRecord)), record, read[at]));
  }
  EXPECT_GT(read[0], read[1]);
}

TEST(LibraryIndex, KeepsTheShareInTheFileWhereTheViewerKnewNone) {
  Card card;
  ASSERT_EQ(card.Leave("a.epub", "A", Share{.percent = 30, .exact = true}), StorageStatus::kOk);
  ASSERT_EQ(card.Leave("b.epub", "B", std::nullopt), StorageStatus::kOk);
  ASSERT_EQ(card.Leave("a.epub", "A", std::nullopt), StorageStatus::kOk);
  EXPECT_EQ(card.Row("a.epub").share, (Share{.percent = 30, .exact = true}));
  card.Forget();
  EXPECT_EQ(card.Row("a.epub").share, (Share{.percent = 30, .exact = true}));
  EXPECT_EQ(card.Row("b.epub").share, std::nullopt);
}

TEST(LibraryIndex, FindsABookWhoseNameChangedOnlyInCase) {
  Card card;
  ASSERT_EQ(card.Leave("Whale.epub", "Moby-Dick", std::nullopt), StorageStatus::kOk);
  ASSERT_EQ(card.Leave("whale.EPUB", "Moby-Dick", std::nullopt), StorageStatus::kOk);
  card.Forget();
  EXPECT_EQ(card.Records(), 1U);
  EXPECT_EQ(card.Row("WHALE.epub").title, "Moby-Dick");
}

TEST(LibraryIndex, GivesTheRecordOfADamagedSectorToTheNextNewBook) {
  Card card;
  for (const char* book : {"a.epub", "b.epub", "c.epub"}) {
    ASSERT_EQ(card.Leave(book, book, std::nullopt), StorageStatus::kOk);
  }
  Bytes bytes = card.storage.Contents(kFile);
  bytes[kRecord + 40] ^= 1U;
  card.storage.Put(kFile, bytes);
  card.Forget();
  EXPECT_FALSE(card.Row("b.epub").known);
  EXPECT_TRUE(card.Row("a.epub").known);
  EXPECT_TRUE(card.Row("c.epub").known);
  ASSERT_EQ(card.Leave("d.epub", "D", std::nullopt), StorageStatus::kOk);
  EXPECT_EQ(card.Records(), 3U);
}

TEST(LibraryIndex, CutsALongTitleAtACharacter) {
  Card card;
  std::string title(bn::reader::kLibraryTitleBytes - 1, 'x');
  title += "\xC3\xA9 and more";
  ASSERT_EQ(card.Leave("a.epub", title, std::nullopt), StorageStatus::kOk);
  card.Forget();
  EXPECT_EQ(card.Row("a.epub").title, title.substr(0, bn::reader::kLibraryTitleBytes - 1));
}

TEST(LibraryIndex, ReadsAtMostEightRecordsAStep) {
  Card card;
  for (int i = 0; i < 20; ++i) {
    ASSERT_EQ(card.Leave(std::to_string(i) + ".epub", "A title", std::nullopt), StorageStatus::kOk);
  }
  card.Forget();
  card.storage.reads.clear();
  EXPECT_EQ(card.Read({"3.epub", "19.epub", "none.epub"}), 3U);
  EXPECT_EQ(card.storage.reads.size(), 3U);
  EXPECT_TRUE(std::ranges::all_of(card.storage.reads, [](const auto& read) { return read.size <= 8 * kRecord; }));
  EXPECT_TRUE(card.index.Rows()[0].known);
  EXPECT_TRUE(card.index.Rows()[1].known);
  EXPECT_FALSE(card.index.Rows()[2].known);
  EXPECT_EQ(card.storage.OpenCount(), 0);
}

TEST(LibraryIndex, SavesNothingWhereItCouldNotReadTheWholeFile) {
  Card card;
  ASSERT_EQ(card.Leave("a.epub", "A", std::nullopt), StorageStatus::kOk);
  card.storage.failReads = true;
  card.index.SetOpen({.name = "a.epub", .row = {.known = true, .title = "A", .share = Share{.percent = 9}}});
  card.Read({"a.epub"});
  EXPECT_FALSE(card.index.SaveDue());  // It might write a second record of the book.
  EXPECT_FALSE(card.index.Rows()[0].isNew);
  EXPECT_EQ(card.index.Rows()[0].share, (Share{.percent = 9}));
  card.storage.failReads = false;
  card.Read({"a.epub"});
  EXPECT_TRUE(card.index.SaveDue());
}

TEST(LibraryIndex, CallsNoBookNewWhereItCouldNotReadTheWholeFile) {
  Card card;
  ASSERT_EQ(card.Leave("a.epub", "A", std::nullopt), StorageStatus::kOk);
  card.Forget();
  card.storage.failReads = true;
  const BookRow row = card.Row("a.epub");
  EXPECT_FALSE(row.known);
  EXPECT_FALSE(row.isNew);
}

TEST(LibraryIndex, GivesTheRecordReadLongestAgoToANewBookOnceTheFileIsFull) {
  Card card;
  Bytes bytes(LibraryIndex::kMostRecords * kRecord);
  for (std::size_t at = 0; at < LibraryIndex::kMostRecords; ++at) {
    const std::string name = std::to_string(at) + ".epub";
    // The record at 700 has the lowest number.
    const auto read = static_cast<std::uint32_t>(at == 700 ? 1 : at + 2);
    StoreLibraryRecord({.name = name, .row = {.known = true, .title = "A title"}}, read,
                       bn::core::Slot(std::span(bytes).subspan(at * kRecord, kRecord)));
  }
  card.storage.Put(kFile, bytes);
  ASSERT_EQ(card.Leave("new.epub", "New", std::nullopt), StorageStatus::kOk);
  card.Forget();
  EXPECT_EQ(card.Records(), LibraryIndex::kMostRecords);
  EXPECT_TRUE(card.Row("new.epub").known);
  EXPECT_FALSE(card.Row("700.epub").known);
  EXPECT_TRUE(card.Row("701.epub").known);
}

// Returns the name and the number of each record, in the order of the file.
std::vector<std::pair<std::string, std::uint32_t>> Stored(const Card& card) {
  std::vector<std::pair<std::string, std::uint32_t>> stored;
  const Bytes& file = card.storage.Contents(kFile);
  for (std::size_t at = 0; at < card.Records(); ++at) {
    LibraryRecord record;
    std::uint32_t read = 0;
    const bool whole =
        LoadLibraryRecord(bn::core::ConstSlot(std::span(file).subspan(at * kRecord, kRecord)), record, read);
    stored.emplace_back(whole ? std::string(record.name) : "-", read);
  }
  return stored;
}

TEST(LibraryIndex, KeepsTheTitleOfABookNeverOpenedUntilTheBookIsOpened) {
  Card card;
  ASSERT_EQ(card.Leave("a.epub", "A", Share{.percent = 5, .exact = true}), StorageStatus::kOk);
  card.Read({"a.epub", "new.epub"});
  EXPECT_TRUE(card.index.CanAdd());
  EXPECT_TRUE(card.index.MayHold("a.epub"));
  EXPECT_FALSE(card.index.MayHold("new.epub"));
  EXPECT_FALSE(card.index.Rows()[1].known);
  ASSERT_EQ(card.index.Add({.name = "new.epub", .row = {.title = "New Title", .author = "Its Author"}}),
            StorageStatus::kOk);
  EXPECT_TRUE(card.index.MayHold("NEW.epub"));
  EXPECT_EQ(card.index.Rows()[1].title, "New Title") << "the row shows it at once";
  EXPECT_EQ(card.index.Rows()[1].author, "Its Author");
  EXPECT_TRUE(card.index.Rows()[1].isNew);
  EXPECT_EQ(Stored(card), (std::vector<std::pair<std::string, std::uint32_t>>{{"a.epub", 1}, {"new.epub", 0}}));

  card.Forget();
  BookRow row = card.Row("new.epub");
  EXPECT_TRUE(row.known);
  EXPECT_TRUE(row.isNew);
  EXPECT_EQ(row.title, "New Title");
  EXPECT_EQ(row.share, std::nullopt);

  // Save() updates the same record once the reader has opened the book, even if
  // nothing else in the record changes.
  ASSERT_EQ(card.Leave("new.epub", "New Title", std::nullopt, "Its Author"), StorageStatus::kOk);
  EXPECT_EQ(Stored(card), (std::vector<std::pair<std::string, std::uint32_t>>{{"a.epub", 1}, {"new.epub", 2}}));
  card.Forget();
  row = card.Row("new.epub");
  EXPECT_TRUE(row.known);
  EXPECT_FALSE(row.isNew);
}

// Returns a cover that the library can show, in an EPUB of `epubBytes`.
// Covers with different values of `number` differ in several fields.
EpubCover CoverIn(std::uint32_t epubBytes, std::uint16_t number = 3) {
  EpubCover cover{.file = {.entry = {},
                           .kind = std::to_underlying(bn::epub::MediaType::kJpeg),
                           .flags = bn::epub::kBundleFilePresent | bn::epub::kBundleFileCover},
                  .number = number,
                  .pictures = 65'535,
                  .epubBytes = epubBytes,
                  .directoryChecksum = 0xC0000000U + number};
  cover.file.entry.headerOffset = 0x80000000U + number;
  cover.file.entry.compressedSize = 0x90000000U + number;
  cover.file.entry.size = 0xA0000000U + number;
  cover.file.entry.crc32 = 0xB0000000U + number;
  cover.file.entry.method = 8;
  cover.file.entry.flags = 0x800;
  cover.file.entry.nameLength = 300;
  return cover;
}

// Returns the fields of a cover in a form that a test can compare.
std::vector<std::uint32_t> NumbersOf(const std::optional<EpubCover>& cover) {
  if (!cover) {
    return {};
  }
  const bn::epub::ZipEntry& entry = cover->file.entry;
  return {entry.headerOffset,
          entry.compressedSize,
          entry.size,
          entry.crc32,
          entry.method,
          entry.flags,
          entry.nameLength,
          cover->file.kind,
          cover->file.flags,
          cover->number,
          cover->pictures,
          cover->epubBytes,
          cover->directoryChecksum};
}

TEST(LibraryIndex, KeepsWhereTheCoverOfABookNeverOpenedIs) {
  Card card;
  card.epubs = {{"a.epub", {.bytes = 100, .modified = 1}},
                {"b.epub", {.bytes = 200, .modified = 2}},
                {"c.epub", {.bytes = 300, .modified = 3}}};
  const std::vector<std::string> names = {"a.epub", "b.epub", "c.epub"};
  card.Read(names);
  // The library cannot show an SVG file as a cover.
  EpubCover drawing = CoverIn(200);
  drawing.file.kind = std::to_underlying(bn::epub::MediaType::kSvg);
  const std::vector<EpubCover> covers = {CoverIn(100, 1), drawing, CoverIn(300, 2)};
  for (std::size_t row = 0; row < names.size(); ++row) {
    EXPECT_FALSE(card.index.Rows()[row].cover);
    EXPECT_EQ(card.index.ReadCover(row), std::nullopt);
    ASSERT_EQ(
        card.index.Add(
            {.name = names[row], .epub = card.epubs[names[row]], .row = {.title = names[row]}, .cover = covers[row]}),
        StorageStatus::kOk);
  }
  for (const bool later : {false, true}) {
    if (later) {
      card.Forget();
      EXPECT_EQ(card.index.ReadCover(0), std::nullopt) << "no page is read";
      card.Begin(names);
      EXPECT_EQ(card.index.ReadCover(0), std::nullopt) << "not while it reads";
      while (card.index.ReadStep()) {
      }
    }
    for (std::size_t row = 0; row < names.size(); ++row) {
      EXPECT_EQ(card.index.Rows()[row].cover, row != 1);
      card.storage.reads.clear();
      EXPECT_EQ(NumbersOf(card.index.ReadCover(row)), row == 1 ? std::vector<std::uint32_t>{} : NumbersOf(covers[row]));
      EXPECT_EQ(card.storage.reads.size(), row == 1 ? 0U : 1U);
      EXPECT_EQ(card.index.Rows()[row].title, names[row]);
    }
    EXPECT_EQ(card.index.ReadCover(names.size()), std::nullopt);
    EXPECT_EQ(card.storage.OpenCount(), 0);
  }

  // Save() stores no cover, because the open book's bundle records it.
  ASSERT_EQ(card.Leave("a.epub", "A", std::nullopt), StorageStatus::kOk);
  card.Forget();
  card.Read(names);
  EXPECT_FALSE(card.index.Rows()[0].cover);
  EXPECT_TRUE(card.index.Rows()[2].cover);
}

TEST(LibraryIndex, KnowsNoCoverOfAnEpubThatAnotherReplacedUntilItIsRead) {
  for (const bool sameSize : {false, true}) {
    SCOPED_TRACE(sameSize);
    Card card;
    card.epubs = {{"a.epub", {.bytes = 100, .modified = 1}}};
    card.Read({"a.epub"});
    ASSERT_EQ(card.index.Add({.name = "a.epub", .epub = card.epubs["a.epub"], .cover = CoverIn(100, 1)}),
              StorageStatus::kOk);
    card.Forget();
    card.epubs["a.epub"] = {.bytes = sameSize ? 100U : 101U, .modified = 2};
    card.Read({"a.epub"});
    EXPECT_TRUE(card.index.Rows()[0].NeedsTitle());
    EXPECT_EQ(card.index.ReadCover(0), std::nullopt);
    const EpubCover cover = CoverIn(card.epubs["a.epub"].bytes, 2);
    ASSERT_EQ(card.index.Add({.name = "a.epub", .epub = card.epubs["a.epub"], .cover = cover}), StorageStatus::kOk);
    EXPECT_EQ(NumbersOf(card.index.ReadCover(0)), NumbersOf(cover));
    EXPECT_EQ(card.Records(), 1U);
  }
}

// Changes the version of the cover rules in the record at position `at`.
void UseOtherCoverRules(Card& card, std::size_t at, std::uint8_t rules) {
  constexpr bn::core::SlotKind kKind = {.magic = {'B', 'N', 'L', 'B'}, .version = bn::reader::kLibraryFormat};
  constexpr std::size_t kAtCoverRules = 15;
  Bytes bytes = card.storage.Contents(kFile);
  const auto slot = bn::core::Slot(std::span(bytes).subspan(at * kRecord, kRecord));
  EXPECT_EQ(slot[kAtCoverRules], bn::epub::kCoverRules);
  LibraryRecord record;
  std::uint32_t read = 0;
  ASSERT_TRUE(LoadLibraryRecord(slot, record, read));
  slot[kAtCoverRules] = rules;
  SealSlot(kKind, read, slot);
  card.storage.Put(kFile, bytes);
}

TEST(LibraryIndex, HasTheCoverLookedForAgainWhereARecordWithoutOneWasMadeUnderOtherRules) {
  // 0 is a record that does not state a version. The other value is from a
  // newer firmware.
  for (const int rules : {0, bn::epub::kCoverRules + 1}) {
    SCOPED_TRACE(rules);
    Card card;
    card.epubs = {{"covered.epub", {.bytes = 100, .modified = 1}},
                  {"new.epub", {.bytes = 200, .modified = 2}},
                  {"read.epub", {.bytes = 300, .modified = 3}},
                  {"plain.epub", {.bytes = 400, .modified = 4}}};
    const std::vector<std::string> names = {"covered.epub", "new.epub", "read.epub", "plain.epub"};
    ASSERT_EQ(card.Leave("read.epub", "Read", Share{.percent = 60, .exact = true}), StorageStatus::kOk);
    card.Forget();
    card.Read(names);
    for (const std::string& name : {names[0], names[1], names[3]}) {
      ASSERT_EQ(card.index.Add({.name = name,
                                .epub = card.epubs[name],
                                .row = {.title = name},
                                .cover = name == names[0] ? CoverIn(100, 1) : EpubCover{}}),
                StorageStatus::kOk);
    }
    // No row needs its EPUB read again under the current rules.
    card.Forget();
    card.Read(names);
    EXPECT_TRUE(std::ranges::none_of(card.index.Rows(), &BookRow::NeedsTitle));
    card.Forget();
    for (std::size_t at = 0; at < names.size(); ++at) {
      ASSERT_NO_FATAL_FAILURE(UseOtherCoverRules(card, at, static_cast<std::uint8_t>(rules)));
    }

    card.Read(names);
    // Only the records without a cover need the EPUB again. Their rows keep
    // their data.
    EXPECT_FALSE(card.index.Rows()[0].NeedsTitle());
    EXPECT_TRUE(card.index.Rows()[0].cover);
    for (std::size_t row = 1; row < names.size(); ++row) {
      EXPECT_TRUE(card.index.Rows()[row].NeedsTitle()) << names[row];
      EXPECT_FALSE(card.index.Rows()[row].cover);
    }
    EXPECT_EQ(card.index.Rows()[1].title, "new.epub");
    EXPECT_TRUE(card.index.Rows()[1].isNew);
    EXPECT_EQ(card.index.Rows()[2].title, "Read");
    // The package reader now finds a cover in two books, but not in the third.
    for (std::size_t row = 1; row < names.size(); ++row) {
      const EpubStamp epub = card.epubs[names[row]];
      ASSERT_EQ(card.index.Add({.name = names[row],
                                .epub = epub,
                                .row = {.title = card.index.Rows()[row].title},
                                .cover = row == 3 ? EpubCover{} : CoverIn(epub.bytes, 2)}),
                StorageStatus::kOk);
    }
    // No row needs its EPUB read again, now or at the next visit.
    for (const bool later : {false, true}) {
      SCOPED_TRACE(later);
      if (later) {
        card.Forget();
        card.Read(names);
      }
      EXPECT_TRUE(std::ranges::none_of(card.index.Rows(), &BookRow::NeedsTitle));
      EXPECT_EQ(NumbersOf(card.index.ReadCover(1)), NumbersOf(CoverIn(200, 2)));
      EXPECT_EQ(NumbersOf(card.index.ReadCover(2)), NumbersOf(CoverIn(300, 2)));
      EXPECT_FALSE(card.index.Rows()[3].cover);
      const BookRow& read = card.index.Rows()[2];
      EXPECT_FALSE(read.isNew) << "a book that has been read stays one";
      EXPECT_EQ(read.title, "Read");
      EXPECT_EQ(read.share, (Share{.percent = 60, .exact = true}));
    }
    EXPECT_EQ(Stored(card), (std::vector<std::pair<std::string, std::uint32_t>>{
                                {"read.epub", 1}, {"covered.epub", 0}, {"new.epub", 0}, {"plain.epub", 0}}));
  }
}

TEST(LibraryIndex, NeverReadsTheEpubOfTheOpenBookForItsCover) {
  Card card;
  ASSERT_EQ(card.Leave("a.epub", "A", Share{.percent = 5, .exact = true}), StorageStatus::kOk);
  ASSERT_NO_FATAL_FAILURE(UseOtherCoverRules(card, 0, 0));
  card.index.SetOpen({.name = "a.epub", .row = {.known = true, .title = "A"}});
  EXPECT_FALSE(card.Row("a.epub").NeedsTitle());
}

TEST(LibraryIndex, HasNoCoverWhereTheCardFailsOrTheRecordIsNoLongerTheBooks) {
  Card card;
  const std::vector<std::string> names = {"a.epub", "b.epub"};
  card.Read(names);
  card.storage.failCreates = StorageStatus::kNoSpace;
  EXPECT_NE(card.index.Add({.name = "a.epub", .row = {.cover = true, .title = "A"}, .cover = CoverIn(0)}),
            StorageStatus::kOk);
  EXPECT_FALSE(card.index.Rows()[0].cover) << "the card has no record of it";
  card.storage.failCreates = StorageStatus::kOk;
  card.Read(names);
  for (const std::string& name : names) {
    ASSERT_EQ(card.index.Add({.name = name, .row = {.title = name}, .cover = CoverIn(0)}), StorageStatus::kOk);
  }
  EXPECT_NE(card.index.ReadCover(1), std::nullopt);
  card.storage.failReads = true;
  EXPECT_EQ(card.index.ReadCover(1), std::nullopt);
  card.storage.failReads = false;
  EXPECT_NE(card.index.ReadCover(1), std::nullopt);
  // Replace the book's record with another book's.
  const Bytes file = card.storage.Contents(kFile);
  Bytes other = file;
  std::copy(file.begin(), file.begin() + kRecord, other.begin() + kRecord);
  card.storage.Put(kFile, other);
  EXPECT_EQ(card.index.ReadCover(1), std::nullopt);
  other = file;
  other[kRecord + 100] ^= 1U;
  card.storage.Put(kFile, other);
  EXPECT_EQ(card.index.ReadCover(1), std::nullopt) << "a damaged record";
  ASSERT_EQ(card.storage.Remove(kFile), StorageStatus::kOk);
  EXPECT_EQ(card.index.ReadCover(1), std::nullopt);
}

TEST(LibraryIndex, ShowsATitleThatTheCardFailsToStore) {
  Card card;
  card.Read({"new.epub", "other.epub"});
  card.storage.failCreates = StorageStatus::kNoSpace;
  EXPECT_EQ(card.index.Add({.name = "new.epub", .row = {.title = "New Title"}}), StorageStatus::kNoSpace);
  EXPECT_EQ(card.index.Rows()[0].title, "New Title");
  EXPECT_FALSE(card.index.CanAdd()) << "what the file holds is not known until it is read again";
  EXPECT_NE(card.index.Add({.name = "other.epub", .row = {.title = "Other"}}), StorageStatus::kOk);
  EXPECT_EQ(card.index.Rows()[1].title, "Other");
  card.storage.failCreates = StorageStatus::kOk;
  card.Read({"new.epub"});
  EXPECT_FALSE(card.index.Rows()[0].known);
  EXPECT_TRUE(card.index.CanAdd());
}

TEST(LibraryIndex, ResumesALongLookupBeforeReadingAnotherSector) {
  Card card;
  Bytes bytes((LibraryIndex::kTagsPerStep + 1) * kRecord);
  StoreLibraryRecord({.name = "last.epub", .row = {.known = true, .title = "Last"}}, 1,
                     bn::core::Slot(std::span(bytes).last(kRecord)));
  card.storage.Put(kFile, bytes);
  card.Read({});
  card.storage.reads.clear();

  card.Begin({"last.epub"});
  EXPECT_TRUE(card.index.ReadStep());
  EXPECT_FALSE(card.index.RowsKnown());
  EXPECT_TRUE(card.storage.reads.empty());
  EXPECT_FALSE(card.index.ReadStep());
  ASSERT_TRUE(card.index.RowsKnown());
  EXPECT_EQ(card.index.Rows()[0].title, "Last");
  EXPECT_EQ(card.storage.reads.size(), 1U);

  // Another page discards the unfinished lookup.
  card.Begin({"last.epub"});
  EXPECT_TRUE(card.index.ReadStep());
  EXPECT_EQ(card.Read({"absent.epub"}), 2U);
  EXPECT_FALSE(card.index.Rows()[0].known);
  EXPECT_EQ(card.storage.reads.size(), 1U);
}

TEST(LibraryIndex, ReadsOnlyTheRecordsOfALaterPagesBooks) {
  Card card;
  constexpr std::size_t kBooks = 200;
  Bytes bytes(kBooks * kRecord);
  for (std::size_t at = 0; at < kBooks; ++at) {
    const std::string name = std::to_string(at) + ".epub";
    StoreLibraryRecord({.name = name, .row = {.known = true, .title = name}}, static_cast<std::uint32_t>(at + 1),
                       bn::core::Slot(std::span(bytes).subspan(at * kRecord, kRecord)));
  }
  card.storage.Put(kFile, bytes);

  // The first page's rows are complete long before the end of the file.
  card.Begin({"3.epub", "9.epub"});
  std::size_t steps = 1;
  while (card.index.ReadStep() && !card.index.RowsKnown()) {
    ++steps;
  }
  EXPECT_EQ(steps, 2U);
  EXPECT_TRUE(card.index.Reading());
  EXPECT_EQ(card.index.Rows()[1].title, "9.epub");
  EXPECT_FALSE(card.index.CanAdd()) << "a book further on might have a record";

  // If a page begins before the pass has ended, the index first looks for the
  // page's books among the records that the pass has read. The pass then
  // continues.
  EXPECT_EQ(card.Read({"5.epub", "150.epub", "none.epub"}), 1 + (kBooks - 16) / LibraryIndex::kRecordsPerStep);
  EXPECT_EQ(card.index.Rows()[0].title, "5.epub");
  EXPECT_EQ(card.index.Rows()[1].title, "150.epub");
  EXPECT_TRUE(card.index.Rows()[2].isNew);
  EXPECT_TRUE(card.index.CanAdd());

  // After the pass, a page costs one sector for each book with a record.
  card.storage.reads.clear();
  card.Read({"0.epub", "77.epub", "199.epub", "none.epub"});
  EXPECT_EQ(card.index.Rows()[1].title, "77.epub");
  EXPECT_EQ(card.index.Rows()[2].title, "199.epub");
  EXPECT_FALSE(card.index.Rows()[3].known);
  EXPECT_TRUE(card.index.Rows()[3].isNew);
  EXPECT_EQ(card.storage.reads.size(), 3U);
  EXPECT_TRUE(std::ranges::all_of(card.storage.reads, [](const auto& read) { return read.size == kRecord; }));
}

TEST(LibraryIndex, DrawsNoRowBeforeItKnowsHowMuchOfTheOpenBookWasRead) {
  // The viewer does not know the percentage, and the record that holds it is
  // late in the file.
  Card card;
  for (int i = 0; i < 20; ++i) {
    ASSERT_EQ(card.Leave(std::to_string(i) + ".epub", "A title", Share{.percent = 30, .exact = true}),
              StorageStatus::kOk);
  }
  card.index.SetOpen({.name = "19.epub", .row = {.known = true, .title = "A title"}});
  card.Begin({"19.epub"});
  EXPECT_TRUE(card.index.ReadStep());
  EXPECT_FALSE(card.index.RowsKnown());
  EXPECT_TRUE(card.index.Rows().empty());
  while (card.index.ReadStep()) {
  }
  EXPECT_EQ(card.index.Rows()[0].share, (Share{.percent = 30, .exact = true}));
}

TEST(LibraryIndex, KeepsOnReadingAfterItSavesTheOpenBook) {
  Card card;
  ASSERT_EQ(card.Leave("a.epub", "A", std::nullopt), StorageStatus::kOk);
  ASSERT_EQ(card.Leave("b.epub", "B", std::nullopt), StorageStatus::kOk);
  // The index needs no other pass: it has updated its results after each write.
  card.storage.reads.clear();
  card.Read({"a.epub", "b.epub"});
  EXPECT_EQ(card.index.Rows()[0].title, "A");
  EXPECT_EQ(card.index.Rows()[1].title, "B");
  EXPECT_EQ(card.storage.reads.size(), 1U) << "the open book's row needs none";
  EXPECT_FALSE(card.index.SaveDue());
  ASSERT_EQ(card.index.Add({.name = "c.epub", .row = {.title = "C"}}), StorageStatus::kOk);
  EXPECT_EQ(Stored(card),
            (std::vector<std::pair<std::string, std::uint32_t>>{{"a.epub", 1}, {"b.epub", 2}, {"c.epub", 0}}));
}

TEST(LibraryIndex, GivesUpBooksNeverOpenedFirstOnceTheFileIsFull) {
  Card card;
  Bytes bytes(LibraryIndex::kMostRecords * kRecord);
  for (std::size_t at = 0; at < LibraryIndex::kMostRecords; ++at) {
    const std::string name = std::to_string(at) + ".epub";
    const auto read = static_cast<std::uint32_t>(at == 900 ? 0 : at + 1);
    StoreLibraryRecord({.name = name, .row = {.known = true, .title = "A title"}}, read,
                       bn::core::Slot(std::span(bytes).subspan(at * kRecord, kRecord)));
  }
  card.storage.Put(kFile, bytes);
  card.Read({"new.epub"});
  EXPECT_FALSE(card.index.CanAdd());
  EXPECT_EQ(card.index.Add({.name = "new.epub", .row = {.title = "New"}}), StorageStatus::kNoSpace);
  EXPECT_EQ(card.index.Rows()[0].title, "New");
  EXPECT_EQ(card.storage.Contents(kFile), bytes);
  ASSERT_EQ(card.Leave("other.epub", "Other", std::nullopt), StorageStatus::kOk);
  card.Forget();
  EXPECT_TRUE(card.Row("other.epub").known);
  EXPECT_FALSE(card.Row("900.epub").known);
  EXPECT_TRUE(card.Row("0.epub").known);
}

TEST(LibraryIndex, TakesAnEpubOfAnotherSizeForABookNeverOpened) {
  Card card;
  card.epubs = {{"a.epub", {.bytes = 100, .modified = 1}}, {"b.epub", {.bytes = 200, .modified = 2}}};
  ASSERT_EQ(card.Leave("a.epub", "A", Share{.percent = 60, .exact = true}), StorageStatus::kOk);
  ASSERT_EQ(card.Leave("b.epub", "B", Share{.percent = 70, .exact = true}), StorageStatus::kOk);
  card.Forget();
  card.epubs["a.epub"] = {.bytes = 101, .modified = 1};
  card.Read({"a.epub", "b.epub"});
  const BookRow& row = card.index.Rows()[0];
  EXPECT_TRUE(row.NeedsTitle());
  EXPECT_TRUE(row.isNew);
  EXPECT_EQ(row.title, "");
  EXPECT_EQ(row.author, "");
  EXPECT_EQ(row.share, std::nullopt);
  EXPECT_FALSE(card.index.Rows()[1].NeedsTitle());
  EXPECT_EQ(card.index.Rows()[1].title, "B");

  // Add() overwrites the old record, and the book counts as never opened.
  ASSERT_EQ(card.index.Add({.name = "a.epub", .epub = card.epubs["a.epub"], .row = {.title = "Another"}}),
            StorageStatus::kOk);
  EXPECT_EQ(row.title, "Another");
  EXPECT_TRUE(row.isNew);
  EXPECT_FALSE(row.NeedsTitle());
  EXPECT_EQ(Stored(card), (std::vector<std::pair<std::string, std::uint32_t>>{{"a.epub", 0}, {"b.epub", 2}}));
  card.Forget();
  const BookRow later = card.Row("a.epub");
  EXPECT_EQ(later.title, "Another");
  EXPECT_TRUE(later.isNew);
  EXPECT_FALSE(later.NeedsTitle());
}

TEST(LibraryIndex, KeepsTheProgressOfAnEpubThatWasCopiedAgain) {
  Card card;
  card.epubs = {{"a.epub", {.bytes = 100, .modified = 1}}};
  ASSERT_EQ(card.Leave("a.epub", "A", Share{.percent = 60, .exact = false}), StorageStatus::kOk);
  card.Forget();
  card.epubs["a.epub"].modified = 9;
  card.Read({"a.epub"});
  const BookRow& row = card.index.Rows()[0];
  EXPECT_TRUE(row.NeedsTitle());
  EXPECT_FALSE(row.isNew);
  EXPECT_EQ(row.title, "A") << "the old title shows until the library has read it again";
  EXPECT_EQ(row.share, (Share{.percent = 60, .exact = false}));

  ASSERT_EQ(card.index.Add({.name = "a.epub", .epub = card.epubs["a.epub"], .row = {.title = "A, Corrected"}}),
            StorageStatus::kOk);
  EXPECT_EQ(row.share, (Share{.percent = 60, .exact = false}));
  EXPECT_EQ(Stored(card), (std::vector<std::pair<std::string, std::uint32_t>>{{"a.epub", 1}}));
  card.Forget();
  const BookRow later = card.Row("a.epub");
  EXPECT_EQ(later.title, "A, Corrected");
  EXPECT_EQ(later.share, (Share{.percent = 60, .exact = false}));
  EXPECT_FALSE(later.isNew);
  EXPECT_FALSE(later.NeedsTitle());
}

TEST(LibraryIndex, KeepsNoShareOfAnEpubThatTheOpenBookHasReplaced) {
  // The viewer does not know the new book's percentage, and the record holds
  // the old book's.
  for (const std::uint32_t bytes : {100U, 101U}) {
    Card card;
    card.epubs = {{"a.epub", {.bytes = 100, .modified = 1}}};
    ASSERT_EQ(card.Leave("a.epub", "A", Share{.percent = 60, .exact = true}), StorageStatus::kOk);
    card.epubs["a.epub"] = {.bytes = bytes, .modified = 2};
    ASSERT_EQ(card.Leave("a.epub", "Another", std::nullopt), StorageStatus::kOk);
    card.Forget();
    const BookRow row = card.Row("a.epub");
    EXPECT_EQ(row.title, "Another");
    EXPECT_FALSE(row.NeedsTitle());
    EXPECT_EQ(row.share.has_value(), bytes == 100U) << bytes;
  }
}

TEST(LibraryIndex, UsesTheListingsTimeOfTheOpenBooksEpub) {
  // The bundle was made on a computer, so its time differs from the listing's.
  Card card;
  card.epubs = {{"a.epub", {.bytes = 100, .modified = 7}}};
  const auto visit = [&card] {
    card.index.SetOpen({.name = "a.epub",
                        .epub = {.bytes = 100, .modified = 3},
                        .row = {.known = true, .title = "A", .share = Share{.percent = 5, .exact = true}}});
    card.Read({"a.epub"});
    const bool due = card.index.SaveDue();
    EXPECT_EQ(card.index.Save(), StorageStatus::kOk);
    return due;
  };
  EXPECT_TRUE(visit());
  EXPECT_FALSE(visit()) << "the second visit changes nothing";
  card.epubs["a.epub"].modified = 8;
  EXPECT_TRUE(visit()) << "the file was copied again, and nothing else has changed";
  card.Forget();
  EXPECT_FALSE(card.Row("a.epub").NeedsTitle());
}

TEST(LibraryIndex, ReplacesAChangedRecordInAFullFileUnlessTheOpenBookTookItsPlace) {
  for (const bool taken : {false, true}) {
    Card card;
    Bytes bytes(LibraryIndex::kMostRecords * kRecord);
    for (std::size_t at = 0; at < LibraryIndex::kMostRecords; ++at) {
      const std::string name = std::to_string(at) + ".epub";
      // Save() overwrites the record of the book read longest ago, which is at
      // position 5 if `taken`, and otherwise at 6.
      const auto read = static_cast<std::uint32_t>(at == (taken ? 5U : 6U) ? 1 : at + 2);
      StoreLibraryRecord({.name = name, .row = {.known = true, .title = "A title"}}, read,
                         bn::core::Slot(std::span(bytes).subspan(at * kRecord, kRecord)));
    }
    card.storage.Put(kFile, bytes);
    card.epubs["5.epub"] = {.bytes = 9, .modified = 9};
    card.index.SetOpen({.name = "new.epub", .row = {.known = true, .title = "New"}});
    card.Read({"5.epub", "new.epub"});
    ASSERT_TRUE(card.index.Rows()[0].NeedsTitle());
    ASSERT_EQ(card.index.Save(), StorageStatus::kOk);
    EXPECT_FALSE(card.index.CanAdd());
    EXPECT_EQ(card.index.Add({.name = "5.epub", .epub = card.epubs["5.epub"], .row = {.title = "Another"}}),
              taken ? StorageStatus::kNoSpace : StorageStatus::kOk);
    EXPECT_EQ(card.index.Rows()[0].title, "Another");
    card.Forget();
    EXPECT_EQ(card.Records(), LibraryIndex::kMostRecords);
    EXPECT_EQ(card.Row("new.epub").title, "New") << "the open book keeps its record";
    EXPECT_EQ(card.Row("5.epub").known, !taken);
  }
}

TEST(LibraryIndex, RejectsARecordWhoseLengthsOrPercentageAreOutOfRange) {
  std::array<std::uint8_t, kRecord> slot{};
  LibraryRecord record;
  std::uint32_t read = 0;
  constexpr bn::core::SlotKind kKind = {.magic = {'B', 'N', 'L', 'B'}, .version = bn::reader::kLibraryFormat};
  const auto loads = [&](std::size_t at, std::uint8_t value) {
    StoreLibraryRecord({.name = "a.epub", .row = {.known = true, .title = "A"}}, 1, slot);
    slot[at] = value;
    SealSlot(kKind, 1, slot);
    return LoadLibraryRecord(slot, record, read);
  };
  EXPECT_TRUE(loads(6, 100));
  EXPECT_FALSE(loads(6, 101));
  EXPECT_FALSE(loads(12, 0));
  EXPECT_FALSE(loads(12, 249));
  EXPECT_FALSE(loads(13, 121));
  EXPECT_FALSE(loads(14, 65));
}

TEST(LibraryIndex, ReadsARecordWhateverItHoldsPastItsLastField) {
  std::array<std::uint8_t, kRecord> slot{};
  constexpr bn::core::SlotKind kKind = {.magic = {'B', 'N', 'L', 'B'}, .version = bn::reader::kLibraryFormat};
  StoreLibraryRecord({.name = "a.epub", .row = {.known = true, .title = "A"}, .cover = CoverIn(0)}, 1, slot);
  EXPECT_TRUE(std::all_of(slot.begin() + 488, slot.begin() + 508, [](std::uint8_t byte) { return byte == 0; }));
  std::fill(slot.begin() + 488, slot.begin() + 508, std::uint8_t{0x5A});
  SealSlot(kKind, 1, slot);
  LibraryRecord record;
  std::uint32_t read = 0;
  ASSERT_TRUE(LoadLibraryRecord(slot, record, read));
  EXPECT_EQ(record.name, "a.epub");
  EXPECT_EQ(record.row.title, "A");
  EXPECT_EQ(NumbersOf(record.cover), NumbersOf(CoverIn(0)));
}

TEST(LibraryIndex, BorrowsItsMemoryFromTheWorkspaceUntilItIsReleased) {
  bn::test::FakeStorage storage;
  ASSERT_EQ(storage.Start(), StorageStatus::kOk);
  bn::reader::ReaderWorkspace workspace;
  ASSERT_TRUE(workspace.Reserve(bn::reader::WorkspaceSizesFor(480)));
  LibraryIndex index(storage, &workspace);
  const std::vector<ListedBook> books = {{.name = "a.epub"}};
  index.SetOpen({.name = books[0].name, .row = {.known = true, .title = "A"}});
  index.BeginRead(books);
  EXPECT_FALSE(index.ReadStep());
  EXPECT_FALSE(workspace.Check().Empty());
  EXPECT_TRUE(index.Rows()[0].known);
  index.Release();
  EXPECT_TRUE(workspace.Check().Empty());
  EXPECT_TRUE(index.Rows().empty());
}

}  // namespace
