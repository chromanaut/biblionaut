// The fuzz target for the library's index (books/library_index.h). The target
// puts a file on the card, reads the rows of a page from it, saves the open
// book's record, adds the records of the books that need a title, and reads the
// file again.
//
// A record is whole if its magic, version, and checksum are valid, and its
// lengths and percentage are in range.
//
// The input:
//
//   byte 0    bit 0: the target repairs the magic, the version, and the
//             checksum of every record
//             bits 1 and 2: the open book: none, a book with another name, or
//             the book of the first or the last record
//             bit 3: whether the open book's percentage is exact
//             bit 4: the target adds the books before it saves the open one
//             bits 5 to 7: how many steps the index first reads for another
//             page
//   byte 1    the share of the open book that the reader has read, in percent.
//             Above 100, the viewer does not know the share. The byte also
//             selects the kind of the added books' covers
//   byte 2    bits 0 and 1: the listed EPUB of the first record's book: the
//             file that the record was written from, a file with another time,
//             or a file with another size
//             bits 2 and 3: the same for the last record's book
//             bit 4: the open book's bundle records another time for its EPUB
//             bit 5: the open book's bundle was built from another EPUB
//   the rest  the file's bytes
//
// The target decodes the file's records itself, from the format's layout, and
// checks that:
//
//   - each step makes at most one read, of at most kRecordsPerStep records.
//     Reading writes nothing, and leaves no file open;
//   - once RowsKnown() returns true, a row is known only if its book is the open
//     book or a whole record names the book. The row then shows what the viewer
//     knew, or what the first such record holds. This is true however far the
//     index had read for another page;
//   - a book is new if it has no record, if its record has the number 0, or if
//     its record was written from an EPUB of another size. In the last case,
//     the row shows nothing from the record;
//   - a row needs its title if its book has no record, or if the record was
//     written from another EPUB. It also needs its title if the record has no
//     cover, and a firmware with other cover rules (kCoverRules) wrote the
//     record. The open book's row never needs its title;
//   - a row has a cover if the record's EPUB has the listed file's size, and
//     the record names a cover that a row can show. The open book's row has
//     none. ReadCover() returns the cover only if the EPUB's time matches too;
//   - if the viewer does not know the open book's share, the open book's row
//     shows the share in the file, provided that the record's EPUB has the same
//     size;
//   - Save() and Add() each change one record of the file, or append one. The
//     rows show an added book immediately, and its record replaces the record
//     of the earlier EPUB. Reading again, with the same index or with a new
//     one, produces the same rows, and leaves nothing to save;
//   - BeginOrder() adds every book that the reader has opened, with the latest
//     number in the book's records;
//   - MayHold() returns true for every book that has a record.

#include <zlib.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "books/book_progress.h"
#include "books/epub_cover.h"
#include "books/library_index.h"
#include "books/listed_book.h"
#include "books/reading_order.h"
#include "core/storage.h"
#include "epub/package.h"
#include "epub/zip.h"
#include "fuzz_support.h"
#include "storage_fakes.h"

namespace {

using bn::reader::BookProgress;
using bn::reader::BookRow;
using bn::reader::EpubStamp;
using bn::reader::LibraryIndex;
using bn::reader::ListedBook;
using bn::reader::ReadingOrder;
using bn::test::FakeStorage;
using Bytes = std::vector<std::uint8_t>;

constexpr std::size_t kSlot = 512;
constexpr std::size_t kPerStep = 8;
// A second definition of the format's layout, independent of the index's own.
constexpr std::uint8_t kVersion = 3;
constexpr std::size_t kAtPercent = 6;
constexpr std::size_t kAtExact = 7;
constexpr std::size_t kAtRead = 8;
constexpr std::size_t kAtNameBytes = 12;
constexpr std::size_t kAtTitleBytes = 13;
constexpr std::size_t kAtAuthorBytes = 14;
constexpr std::size_t kAtCoverRules = 15;
constexpr std::size_t kAtName = 16;
constexpr std::size_t kAtTitle = 264;
constexpr std::size_t kAtAuthor = 384;
constexpr std::size_t kAtEpubBytes = 448;
constexpr std::size_t kAtEpubModified = 452;
constexpr std::size_t kAtCover = 456;
constexpr std::size_t kCoverBytes = 32;
constexpr std::size_t kAtChecksum = 508;
// The longest file that the target uses: the records of two steps, and part of
// another record.
constexpr std::size_t kMostBytes = (2 * kPerStep * kSlot) + 100;

struct Known {
  std::string name;
  std::string title;
  std::string author;
  std::optional<BookProgress::Share> share;
  bool isNew = false;
  EpubStamp epub;
  std::uint32_t read = 0;
  Bytes cover;  // The record's bytes for a cover that a row can show, or none.
  std::uint8_t coverRules = bn::epub::kCoverRules;
};

std::uint32_t Checksum(const std::uint8_t* slot) { return static_cast<std::uint32_t>(crc32(0, slot, kAtChecksum)); }

void Repair(std::uint8_t* slot) {
  const std::string magic = "BNLB";
  std::ranges::copy(magic, slot);
  slot[4] = kVersion;
  slot[5] = 0;
  const std::uint32_t checksum = Checksum(slot);
  for (std::size_t i = 0; i < 4; ++i) {
    slot[kAtChecksum + i] = static_cast<std::uint8_t>(checksum >> (8 * i));
  }
}

std::uint32_t Load32(const std::uint8_t* at) {
  std::uint32_t value = 0;
  for (std::size_t i = 0; i < 4; ++i) {
    value |= std::uint32_t{at[i]} << (8 * i);
  }
  return value;
}

std::uint32_t Load16(const std::uint8_t* at) { return at[0] | (std::uint32_t{at[1]} << 8U); }

// Returns a record's 32 bytes for a cover, or none unless the cover's file is
// in the EPUB, is a JPEG, a PNG, or a GIF, and has a valid number among the
// book's pictures.
Bytes LoadCover(const std::uint8_t* at) {
  const bool pixels = at[22] == std::to_underlying(bn::epub::MediaType::kJpeg) ||
                      at[22] == std::to_underlying(bn::epub::MediaType::kPng) ||
                      at[22] == std::to_underlying(bn::epub::MediaType::kGif);
  return pixels && (at[23] & 2U) != 0 && Load16(at + 24) < Load16(at + 26) ? Bytes(at, at + kCoverBytes) : Bytes();
}

// Returns whether `cover` matches those bytes.
bool IsCover(const bn::reader::EpubCover& cover, const Bytes& bytes) {
  const std::uint8_t* const at = bytes.data();
  const bn::epub::ZipEntry& entry = cover.file.entry;
  return entry.headerOffset == Load32(at) && entry.compressedSize == Load32(at + 4) && entry.size == Load32(at + 8) &&
         entry.crc32 == Load32(at + 12) && entry.method == Load16(at + 16) && entry.flags == Load16(at + 18) &&
         entry.nameLength == Load16(at + 20) && cover.file.kind == at[22] && cover.file.flags == at[23] &&
         cover.number == Load16(at + 24) && cover.pictures == Load16(at + 26) &&
         cover.directoryChecksum == Load32(at + 28);
}

// Returns what the record at `slot` holds, or nothing if it is not whole.
std::optional<Known> Load(const std::uint8_t* slot) {
  const std::uint32_t checksum = Load32(slot + kAtChecksum);
  const std::size_t name = slot[kAtNameBytes];
  const std::size_t title = slot[kAtTitleBytes];
  const std::size_t author = slot[kAtAuthorBytes];
  const std::uint8_t percent = slot[kAtPercent];
  if (std::string(slot, slot + 4) != "BNLB" || slot[4] != kVersion || slot[5] != 0 || checksum != Checksum(slot) ||
      name == 0 || name > kAtTitle - kAtName || title > kAtAuthor - kAtTitle || author > 64 ||
      (percent > 100 && percent != 255)) {
    return std::nullopt;
  }
  Known known{.name = std::string(slot + kAtName, slot + kAtName + name),
              .title = std::string(slot + kAtTitle, slot + kAtTitle + title),
              .author = std::string(slot + kAtAuthor, slot + kAtAuthor + author),
              .share = std::nullopt,
              .isNew = Load32(slot + kAtRead) == 0,
              .epub = {.bytes = Load32(slot + kAtEpubBytes), .modified = Load32(slot + kAtEpubModified)},
              .read = Load32(slot + kAtRead),
              .cover = LoadCover(slot + kAtCover),
              .coverRules = slot[kAtCoverRules]};
  if (percent != 255) {
    known.share = BookProgress::Share{.percent = percent, .exact = slot[kAtExact] != 0};
  }
  return known;
}

std::vector<std::optional<Known>> LoadAll(const Bytes& file) {
  std::vector<std::optional<Known>> records;
  for (std::size_t at = 0; at + kSlot <= file.size(); at += kSlot) {
    records.push_back(Load(file.data() + at));
  }
  return records;
}

std::string Lower(std::string text) {
  std::ranges::transform(text, text.begin(),
                         [](char ch) { return ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch - 'A' + 'a') : ch; });
  return text;
}

const Known* Find(const std::vector<std::optional<Known>>& records, const std::string& name) {
  for (const auto& record : records) {
    if (record && Lower(record->name) == Lower(name)) {
      return &*record;
    }
  }
  return nullptr;
}

// Returns the current bytes of the index's file.
Bytes FileNow(const FakeStorage& storage) { return storage.Contents(std::string(LibraryIndex::kPath)); }

// The rows that a page must show: the open book's row as the viewer knew it,
// and every other book's row from the file.
struct Page {
  const std::vector<ListedBook>& books;
  const std::optional<Known>& open;
  const std::vector<std::optional<Known>>& records;

  void Check(const LibraryIndex& index) const {
    BN_FUZZ_CHECK(index.Rows().size() == books.size(), "there is a row for each book");
    for (std::size_t i = 0; i < books.size(); ++i) {
      const BookRow& row = index.Rows()[i];
      const bool isOpen = open && Lower(open->name) == Lower(books[i].name);
      const Known* known = isOpen ? &*open : Find(records, books[i].name);
      BN_FUZZ_CHECK(row.known == (known != nullptr), "a row is known where a whole record names its book");
      const bool another = !isOpen && known != nullptr && known->epub.bytes != books[i].epub.bytes;
      BN_FUZZ_CHECK(row.isNew == (known == nullptr || known->isNew || another),
                    "a book without a record, or with the number 0, or of another size, is new");
      const bool lookAgain = known != nullptr && known->cover.empty() && known->coverRules != bn::epub::kCoverRules;
      BN_FUZZ_CHECK(row.NeedsTitle() == (known == nullptr || (!isOpen && (known->epub != books[i].epub || lookAgain))),
                    "a row needs its title where the file is not the record's, or its cover is to be looked for");
      BN_FUZZ_CHECK(row.cover == (known != nullptr && !isOpen && !another && !known->cover.empty()),
                    "a row has a cover where the record of its book says where it is");
      if (another) {
        BN_FUZZ_CHECK(row.title.empty() && row.author.empty() && !row.share, "another book's row shows nothing");
      } else if (known != nullptr) {
        BN_FUZZ_CHECK(row.title == known->title && row.author == known->author && row.share == known->share,
                      "a row shows what the first record holds");
      }
    }
  }
};

// Checks the cover of each row with ReadCover(), after the index has read the
// page.
void CheckCovers(FakeStorage& storage, LibraryIndex& index, const Page& page) {
  for (std::size_t i = 0; i < page.books.size(); ++i) {
    const std::size_t reads = storage.reads.size();
    const std::optional<bn::reader::EpubCover> cover = index.ReadCover(i);
    BN_FUZZ_CHECK(storage.reads.size() <= reads + 1 && storage.OpenCount() == 0, "a cover costs at most one read");
    const Known* known = Find(page.records, page.books[i].name);
    const bool has = index.Rows()[i].cover && known != nullptr && known->epub == page.books[i].epub;
    BN_FUZZ_CHECK(cover.has_value() == has, "a cover is read where the record is of this EPUB");
    BN_FUZZ_CHECK(!cover || (IsCover(*cover, known->cover) && cover->epubBytes == page.books[i].epub.bytes),
                  "the cover is the record's");
  }
}

// Reads the rows of a page, for at most `most` steps, and checks the rows and
// the work of each step.
void Read(FakeStorage& storage, LibraryIndex& index, const Page& page, std::size_t most = SIZE_MAX) {
  const Bytes before = FileNow(storage);
  index.BeginRead(page.books);
  bool more = true;
  for (std::size_t steps = 0; more && steps < most; ++steps) {
    const std::size_t reads = storage.reads.size();
    more = index.ReadStep();
    BN_FUZZ_CHECK(storage.reads.size() <= reads + 1, "a step makes at most one read");
    BN_FUZZ_CHECK(storage.reads.size() == reads || storage.reads.back().size <= kPerStep * kSlot,
                  "a read is of at most eight records");
    // The index makes one pass over the file, and a step for each record that
    // it had read before.
    BN_FUZZ_CHECK(steps <= (page.records.size() / kPerStep) + 1 + page.records.size(), "the reading ends");
    if (index.RowsKnown()) {
      page.Check(index);
    }
  }
  BN_FUZZ_CHECK(more || (index.RowsKnown() && storage.OpenCount() == 0), "no file is left open");
  if (!more) {
    CheckCovers(storage, index, page);
  }
  BN_FUZZ_CHECK(FileNow(storage) == before, "reading writes nothing");
  for (const auto& record : page.records) {
    BN_FUZZ_CHECK(more || !record || index.MayHold(record->name), "a book with a record may have one");
  }
}

// Checks what BeginOrder() adds to an order.
void CheckOrder(FakeStorage& storage, LibraryIndex& index, const std::vector<ListedBook>& books,
                const std::vector<std::optional<Known>>& records) {
  ReadingOrder order;
  index.BeginOrder(order);
  std::size_t steps = 1;
  for (; index.ReadStep(); ++steps) {
    BN_FUZZ_CHECK(steps <= records.size() / kPerStep, "the pass reads eight records in a step");
  }
  BN_FUZZ_CHECK(storage.OpenCount() == 0, "no file is left open");
  const auto wasRead = [](const auto& record) { return record && !record->isNew; };
  BN_FUZZ_CHECK(order.Count() == static_cast<std::size_t>(std::ranges::count_if(records, wasRead)),
                "the order has each record of a book that was read");
  for (const ListedBook& book : books) {
    std::uint32_t read = 0;
    for (const auto& record : records) {
      if (record && Lower(record->name) == Lower(book.name) && record->epub.bytes == book.epub.bytes) {
        read = std::max(read, record->read);
      }
    }
    BN_FUZZ_CHECK(order.ReadOf(book.name, book.epub.bytes) == std::min(read, ReadingOrder::kOpenInOtherCase - 1),
                  "a book has the latest number of its records");
  }
}

// Checks what a write did to the file, and returns the file's records.
std::vector<std::optional<Known>> Written(const FakeStorage& storage, const Bytes& before) {
  BN_FUZZ_CHECK(storage.OpenCount() == 0, "no file is left open");
  const Bytes& after = storage.Contents(std::string(LibraryIndex::kPath));
  // The write must change or append exactly one record.
  std::size_t changed = 0;
  for (std::size_t at = 0; at < after.size(); at += kSlot) {
    const std::size_t end = std::min(at + kSlot, after.size());
    const bool same = end <= before.size() && std::equal(after.begin() + static_cast<std::ptrdiff_t>(at),
                                                         after.begin() + static_cast<std::ptrdiff_t>(end),
                                                         before.begin() + static_cast<std::ptrdiff_t>(at));
    changed += same ? 0 : 1;
  }
  BN_FUZZ_CHECK(changed == 1, "a write changes one record");
  BN_FUZZ_CHECK(after.size() >= before.size() && after.size() < before.size() + kSlot + 1,
                "the file grows by at most one record");
  return LoadAll(after);
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size < 3) {
    return 0;
  }
  const std::uint32_t choices = data[0];
  const std::uint8_t percent = data[1];
  const std::uint32_t epubs = data[2];
  Bytes file(data + 3, data + std::min(size, kMostBytes + 3));
  if ((choices & 1U) != 0) {
    for (std::size_t at = 0; at + kSlot <= file.size(); at += kSlot) {
      Repair(file.data() + at);
    }
  }
  std::vector<std::optional<Known>> records = LoadAll(file);

  // A page of rows: a book that no record is likely to name, and the books of
  // the first and the last record.
  std::vector<ListedBook> books = {{.name = "another.epub", .epub = {.bytes = 7, .modified = 7}}};
  const auto list = [&books, &records](std::size_t at, std::uint32_t choice) {
    if (at >= records.size() || !records[at]) {
      return;
    }
    // The card treats names that differ only in case as one file, and lists it
    // once.
    const Known& known = *records[at];
    if (std::ranges::any_of(books, [&known](const auto& other) { return Lower(other.name) == Lower(known.name); })) {
      return;
    }
    books.push_back({.name = known.name,
                     .epub = {.bytes = known.epub.bytes + (choice == 2 ? 1U : 0U),
                              .modified = known.epub.modified + (choice == 1 ? 1U : 0U)}});
  };
  list(0, epubs & 3U);
  list(records.size() - 1, (epubs >> 2U) & 3U);
  std::optional<Known> open;
  EpubStamp bundled;
  if (const std::size_t which = (choices >> 1U) & 3U; which != 0) {
    const ListedBook& book = books[std::min(which - 1, books.size() - 1)];
    open = Known{.name = book.name, .title = "Open", .author = "Author", .share = {}, .epub = book.epub, .cover = {}};
    // The index uses the listing's time instead of the bundle's, unless the
    // bundle was built from an EPUB of another size.
    bundled = book.epub;
    if ((epubs & 32U) != 0) {
      ++bundled.bytes;
    }
    if ((epubs & 16U) != 0) {
      ++bundled.modified;
    }
    open->epub = bundled.bytes == book.epub.bytes ? book.epub : bundled;
    if (percent <= 100) {
      open->share = BookProgress::Share{.percent = percent, .exact = (choices & 8U) != 0};
    }
  }

  const std::string path(LibraryIndex::kPath);
  FakeStorage storage;
  BN_FUZZ_CHECK(storage.Start() == bn::core::StorageStatus::kOk, "the storage would not start");
  storage.Put(path, file);
  LibraryIndex index(storage);
  const auto setOpen = [&index, &open, &bundled] {
    if (open) {
      index.SetOpen({.name = open->name,
                     .epub = bundled,
                     .row = {.known = true, .title = open->title, .author = open->author, .share = open->share}});
    }
  };
  setOpen();
  // The row shows the share in the file if the viewer does not know the share.
  if (open && !open->share) {
    if (const Known* kept = Find(records, open->name); kept != nullptr && kept->epub.bytes == open->epub.bytes) {
      open->share = kept->share;
    }
  }
  const Page page{.books = books, .open = open, .records = records};
  const std::vector<ListedBook> other = {books.back()};
  Read(storage, index, {.books = other, .open = open, .records = records}, choices >> 5U);
  Read(storage, index, page);
  BN_FUZZ_CHECK(open || !index.SaveDue(), "only an open book is saved");

  const auto save = [&] {
    if (!open || !index.SaveDue()) {
      return;
    }
    const Bytes before = FileNow(storage);
    BN_FUZZ_CHECK(index.Save() == bn::core::StorageStatus::kOk, "the card takes the record");
    records = Written(storage, before);
    const Known* record = Find(records, open->name);
    BN_FUZZ_CHECK(record != nullptr && !record->isNew && record->title == open->title &&
                      record->author == open->author && record->share == open->share && record->epub == open->epub,
                  "the open book has a record");
  };
  const auto add = [&] {
    BN_FUZZ_CHECK(index.CanAdd(), "there is room in so short a file");
    for (std::size_t i = 0; i < books.size(); ++i) {
      const BookRow was = index.Rows()[i];
      if (!was.NeedsTitle()) {
        continue;
      }
      const Bytes before = FileNow(storage);
      const auto title = std::to_string(i) + " added";
      // A cover of any kind of file, some of which a row cannot show.
      bn::reader::EpubCover cover{.file = {.entry = {},
                                           .kind = static_cast<std::uint8_t>(percent % 12U),
                                           .flags = static_cast<std::uint8_t>(epubs & 3U)},
                                  .number = static_cast<std::uint16_t>(i),
                                  .pictures = static_cast<std::uint16_t>(choices & 3U),
                                  .epubBytes = books[i].epub.bytes,
                                  .directoryChecksum = 0x89ABCDEF};
      cover.file.entry.headerOffset = 0x01234567;
      cover.file.entry.crc32 = 0xFEDCBA98;
      BN_FUZZ_CHECK(index.Add({.name = books[i].name,
                               .epub = books[i].epub,
                               .row = {.title = title, .author = "Another"},
                               .cover = cover}) == bn::core::StorageStatus::kOk,
                    "the card takes the record");
      BN_FUZZ_CHECK(index.Rows()[i].cover == cover.Shown(), "the row has the cover at once");
      BN_FUZZ_CHECK(!was.known || FileNow(storage).size() == before.size(), "a new title replaces the old record");
      records = Written(storage, before);
      page.Check(index);
      CheckCovers(storage, index, page);
      const BookRow& row = index.Rows()[i];
      BN_FUZZ_CHECK(row.title == title && !row.NeedsTitle() && index.MayHold(books[i].name),
                    "the added book has a row");
      BN_FUZZ_CHECK(row.isNew == was.isNew && row.share == was.share, "the row keeps its progress");
    }
  };
  if ((choices & 16U) != 0) {
    add();
    save();
  } else {
    save();
    add();
  }

  // The index must be consistent with the file after its own writes.
  Read(storage, index, page);
  setOpen();
  Read(storage, index, page);
  BN_FUZZ_CHECK(!index.SaveDue(), "nothing is left to save");
  index.Release();
  LibraryIndex later(storage);
  const std::optional<Known> none;
  CheckOrder(storage, later, books, records);
  Read(storage, later, {.books = books, .open = none, .records = records});
  return 0;
}
