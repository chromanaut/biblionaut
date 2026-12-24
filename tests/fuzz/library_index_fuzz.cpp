// The fuzz target for the library's index (reader/library_index.h). The target
// reads a file from the card for the rows of a page, saves the open book's
// record into it and reads it again.
//
// The input:
//
//   byte 0   bit 0: the target repairs the magic, the version and the checksum
//                   of every record
//            bits 1 and 2: the open book: none, a book of another name, or the
//                   book of the first or of the last record
//   byte 1   how much of the open book had been read, in percent; above 100,
//            the viewer did not know
//   the rest    the file's bytes
//
// What must hold, whatever the bytes are:
//
//   - reading makes one read of at most eight records in each step, writes
//     nothing, and leaves no file open;
//   - a row is known only if its book is the open one or a whole record names
//     it, which the target works out from the format's layout (and zlib's
//     CRC-32), and it then shows what the first such record holds;
//   - the open book's row shows what the viewer knew, and the share in the file
//     where the viewer knew none;
//   - saving changes one record of the file, or adds one at its end. Reading
//     again shows the same rows, and then nothing is left to save.

#include <zlib.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "core/storage.h"
#include "fuzz_support.h"
#include "reader/book_progress.h"
#include "reader/library_index.h"
#include "storage_fakes.h"

namespace {

using bn::reader::BookProgress;
using bn::reader::BookRow;
using bn::reader::LibraryIndex;
using bn::test::FakeStorage;
using Bytes = std::vector<std::uint8_t>;

constexpr std::size_t kSlot = 512;
constexpr std::size_t kPerStep = 8;
// The format's layout, written out here a second time.
constexpr std::uint8_t kVersion = 1;
constexpr std::size_t kAtPercent = 6;
constexpr std::size_t kAtExact = 7;
constexpr std::size_t kAtNameBytes = 12;
constexpr std::size_t kAtTitleBytes = 13;
constexpr std::size_t kAtAuthorBytes = 14;
constexpr std::size_t kAtName = 16;
constexpr std::size_t kAtTitle = 264;
constexpr std::size_t kAtAuthor = 384;
constexpr std::size_t kAtChecksum = 508;
// The longest file the target uses: two steps' records, and part of another.
constexpr std::size_t kMostBytes = (2 * kPerStep * kSlot) + 100;

struct Known {
  std::string name;
  std::string title;
  std::string author;
  std::optional<BookProgress::Share> share;
};

std::uint32_t Checksum(const std::uint8_t* slot) { return static_cast<std::uint32_t>(crc32(0, slot, kAtChecksum)); }

void Repair(std::uint8_t* slot) {
  const std::string magic = "BNLB";
  std::copy(magic.begin(), magic.end(), slot);
  slot[4] = kVersion;
  slot[5] = 0;
  const std::uint32_t checksum = Checksum(slot);
  for (std::size_t i = 0; i < 4; ++i) {
    slot[kAtChecksum + i] = static_cast<std::uint8_t>(checksum >> (8 * i));
  }
}

// What the record at `slot` holds, if it is whole.
std::optional<Known> Load(const std::uint8_t* slot) {
  std::uint32_t checksum = 0;
  for (std::size_t i = 0; i < 4; ++i) {
    checksum |= std::uint32_t{slot[kAtChecksum + i]} << (8 * i);
  }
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
              .share = std::nullopt};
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

// Reads the rows of `names`, and checks the work that each step does.
void Read(FakeStorage& storage, LibraryIndex& index, const std::vector<std::string>& names, std::size_t records) {
  const Bytes before = storage.Contents(std::string(LibraryIndex::kPath));
  storage.reads.clear();
  index.BeginRead(names);
  std::size_t steps = 0;
  bool more = true;
  while (more) {
    const std::size_t reads = storage.reads.size();
    more = index.ReadStep();
    ++steps;
    BN_FUZZ_CHECK(storage.reads.size() <= reads + 1, "a step makes at most one read");
    BN_FUZZ_CHECK(steps <= (records / kPerStep) + 1, "the pass ends once it has read the file");
  }
  BN_FUZZ_CHECK(std::ranges::all_of(storage.reads, [](const auto& read) { return read.size <= kPerStep * kSlot; }),
                "a read is of at most eight records");
  BN_FUZZ_CHECK(storage.OpenCount() == 0, "no file is left open");
  BN_FUZZ_CHECK(storage.Contents(std::string(LibraryIndex::kPath)) == before, "reading writes nothing");
}

void CheckRow(const BookRow& row, const Known* known) {
  BN_FUZZ_CHECK(row.known == (known != nullptr), "a row is known where a whole record names its book");
  BN_FUZZ_CHECK(row.isNew != row.known, "a book without a record is new");
  if (known != nullptr) {
    BN_FUZZ_CHECK(row.title == known->title && row.author == known->author && row.share == known->share,
                  "a row shows what the first record holds");
  }
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size < 2) {
    return 0;
  }
  const std::uint32_t choices = data[0];
  const std::uint8_t percent = data[1];
  Bytes file(data + 2, data + std::min(size, kMostBytes + 2));
  if ((choices & 1U) != 0) {
    for (std::size_t at = 0; at + kSlot <= file.size(); at += kSlot) {
      Repair(file.data() + at);
    }
  }
  const std::vector<std::optional<Known>> records = LoadAll(file);

  // A page of rows: a book that no record is likely to name, and those of the
  // first and the last record.
  std::vector<std::string> names = {"another.epub"};
  for (const std::size_t at : {std::size_t{0}, records.size() - 1}) {
    if (at >= records.size()) {
      continue;
    }
    if (const std::optional<Known>& record = records[at]) {
      names.push_back(record->name);
    }
  }
  std::optional<Known> open;
  if (const std::size_t which = (choices >> 1U) & 3U; which != 0) {
    open =
        Known{.name = names[std::min(which - 1, names.size() - 1)], .title = "Open", .author = "Author", .share = {}};
    if (percent <= 100) {
      open->share = BookProgress::Share{.percent = percent, .exact = (choices & 8U) != 0};
    }
  }

  const std::string path(LibraryIndex::kPath);
  FakeStorage storage;
  BN_FUZZ_CHECK(storage.Start() == bn::core::StorageStatus::kOk, "the storage would not start");
  storage.Put(path, file);
  LibraryIndex index(storage);
  const auto setOpen = [&index, &open] {
    if (open) {
      index.SetOpen({.name = open->name,
                     .row = {.known = true, .title = open->title, .author = open->author, .share = open->share}});
    }
  };
  setOpen();
  Read(storage, index, names, records.size());
  if (open && !open->share) {
    if (const Known* kept = Find(records, open->name)) {
      open->share = kept->share;
    }
  }
  const auto checkRows = [&] {
    for (std::size_t i = 0; i < names.size(); ++i) {
      const bool isOpen = open && Lower(open->name) == Lower(names[i]);
      CheckRow(index.Rows()[i], isOpen ? &*open : Find(records, names[i]));
    }
  };
  checkRows();
  BN_FUZZ_CHECK(open || !index.SaveDue(), "only an open book is saved");

  if (open && index.SaveDue()) {
    BN_FUZZ_CHECK(index.Save() == bn::core::StorageStatus::kOk, "the card takes the record");
    BN_FUZZ_CHECK(storage.OpenCount() == 0, "no file is left open");
    const Bytes& after = storage.Contents(path);
    // One record is another's, or new, and every other byte is as it was.
    std::size_t changed = 0;
    for (std::size_t at = 0; at < after.size(); at += kSlot) {
      const std::size_t end = std::min(at + kSlot, after.size());
      const bool same = end <= file.size() && std::equal(after.begin() + static_cast<std::ptrdiff_t>(at),
                                                         after.begin() + static_cast<std::ptrdiff_t>(end),
                                                         file.begin() + static_cast<std::ptrdiff_t>(at));
      changed += same ? 0 : 1;
    }
    BN_FUZZ_CHECK(changed == 1, "saving changes one record");
    BN_FUZZ_CHECK(after.size() >= file.size() && after.size() < file.size() + kSlot + 1,
                  "the file grows by at most one record");
    const std::vector<std::optional<Known>> saved = LoadAll(after);
    const Known* record = Find(saved, open->name);
    BN_FUZZ_CHECK(record != nullptr, "the open book has a record");
    CheckRow({.known = true, .title = open->title, .author = open->author, .share = open->share}, record);

    setOpen();
    Read(storage, index, names, saved.size());
    checkRows();
    BN_FUZZ_CHECK(!index.SaveDue(), "nothing is left to save");
  }
  index.Release();
  return 0;
}
