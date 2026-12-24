#include "reader/library_index.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/slot_file.h"
#include "core/storage.h"
#include "reader/book_progress.h"
#include "reader/workspace.h"
#include "storage_fakes.h"

namespace {

using bn::core::StorageStatus;
using bn::reader::BookProgress;
using bn::reader::BookRow;
using bn::reader::LibraryIndex;
using bn::reader::LibraryRecord;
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
  std::vector<std::string> names;

  // Reads what is known of the books named. Returns how many steps it took.
  std::size_t Read(std::vector<std::string> books) {
    names = std::move(books);
    index.BeginRead(names);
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
  // Leaves a book for the library, which reads its first page and saves.
  StorageStatus Leave(const std::string& book, std::string_view title, std::optional<Share> share,
                      std::string_view author = "An Author") {
    index.SetOpen({.name = book, .row = {.known = true, .title = title, .author = author, .share = share}});
    Read({book});
    return index.Save();
  }
  // A library that enters later, with no book open.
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

TEST(LibraryIndex, BorrowsItsMemoryFromTheWorkspaceUntilItIsReleased) {
  bn::test::FakeStorage storage;
  ASSERT_EQ(storage.Start(), StorageStatus::kOk);
  bn::reader::ReaderWorkspace workspace;
  ASSERT_TRUE(workspace.Reserve(480));
  LibraryIndex index(storage, &workspace);
  const std::vector<std::string> names = {"a.epub"};
  index.SetOpen({.name = names[0], .row = {.known = true, .title = "A"}});
  index.BeginRead(names);
  EXPECT_FALSE(workspace.Check().Empty());
  EXPECT_TRUE(index.Rows()[0].known);
  index.Release();
  EXPECT_TRUE(workspace.Check().Empty());
  EXPECT_TRUE(index.Rows().empty());
}

}  // namespace
