// The fuzz target for a bundle (epub/bundle.h): the target opens a file
// from the card, reads it, and adds two chapters to it.
//
// The input:
//
//   byte 0   bit 0: the target repairs the header page's checksum
//            bit 1: the target repairs the checksum of each slot, where the
//                   header places a slot and the file is long enough to
//                   hold it
//            bits 2 and 3: the length of the segment that the target then
//                   commits: none, 1 byte, 512, or 700
//            bits 4 to 7: which chapter the target commits it as, among
//                   those the bundle has
//   two bytes   the file's length, in units of four bytes
//   the rest    the file's bytes that are not zero, in pieces: where a
//               piece goes, in units of four bytes (two bytes), its length
//               (two bytes), and its bytes. A file longer than the stated
//               length is as long as its pieces make it.
//
// A bundle is mostly pages of zeros, around a header of a hundred bytes,
// the tables, and two slots. Given whole, an input would be sixteen
// kilobytes, of which the engine could usefully change little.
//
// What must hold, whatever the bytes are:
//
//   - opening ends in a status, in no more steps than twice the file's
//     pages and a few more. Each step makes at most one read of storage, of
//     at most a page, and no write;
//   - a file that does not open leaves nothing open to query. A file too
//     short for a header page, or one that does not begin as a header page
//     does, is not a bundle;
//   - a file that opens has a header page and a slot that pass their
//     checksums, which the target computes itself from the format's layout;
//   - of the slots that pass their checksums and hold valid values, the slot in
//     force is the one with the higher sequence number, or the first where both
//     have the same. The sequence number, the end of the segments, the records
//     and the totals that the bundle reports are those in that slot's bytes,
//     which the target reads and adds up itself;
//   - in a bundle that opens, the tables follow one another from the end of
//     the first page, before the slots. The segments begin after the slots
//     and end on a sector boundary within the file. Every chapter's record
//     is valid, with its segment among the segments and its directory
//     inside that segment. The first and last records of the spine and of
//     the pictures can be read. Each of the book's strings reads as a plain
//     reading of the string table has it, truncated to the room available,
//     or the bundle reports it damaged where a length runs past the table's
//     end, in no more than ten reads of storage. Each table checks as whole
//     or as damaged, as it actually is, a page of the file per step. The index
//     of the contents (epub/contents_index.h) has the entries that the contents
//     table holds whole, up to the first that does not fit in it, each as a
//     plain reading of the table has it (contents_check.h);
//   - a chapter committed to the bundle, and then a second one, are found
//     again when the target opens the file afresh, with the sequence number
//     two past the one before. The segments end where the last segment's
//     last sector does, every other record is unchanged, and the chapters'
//     totals are those that the bundle reported before the target closed
//     it. Each commit wrote one page of a slot per step, to one slot only,
//     and wrote nothing over the header or the tables. With the slot it
//     wrote damaged, the file opens as the bundle it was before the commit,
//     since the commit left the other slot unchanged;
//   - the first commit, the first since the bundle was opened, wrote every
//     page of its slot. The second wrote the other slot, and only the
//     pages in which the two slots differ, each once, which the target
//     works out from the format's layout: at most six, in no more steps than
//     those pages and three. It may write them in any order, since it writes
//     first the page that the bundle holds in memory. The slot it wrote
//     passes its checksum, which the target computes itself.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "contents_check.h"
#include "core/block_file.h"
#include "core/checksum.h"
#include "core/storage.h"
#include "epub/bundle.h"
#include "fuzz_support.h"
#include "storage_fakes.h"

namespace {

using bn::core::BlockFile;
using bn::core::OpenMode;
using bn::core::StorageStatus;
using bn::epub::Bundle;
using bn::epub::BundleChapter;
using bn::epub::BundleStatus;
using bn::epub::BundleString;
using bn::epub::BundleTable;
using bn::epub::BundleTotals;
using bn::epub::ChapterState;
using bn::test::FakeStorage;
using Bytes = std::vector<std::uint8_t>;

const char* const kPath = "/b";
// How many of a bundle's chapters the target examines: a file can claim
// 65,535 of them in a few bytes.
constexpr std::size_t kLookedAt = 200;

std::uint32_t Get16(const Bytes& from, std::size_t at) {
  return std::uint32_t{from[at]} | (std::uint32_t{from[at + 1]} << 8U);
}

std::uint32_t Get32(const Bytes& from, std::size_t at) { return Get16(from, at) | (Get16(from, at + 2) << 16U); }

void Put32(Bytes& to, std::size_t at, std::uint32_t value) {
  for (std::size_t byte = 0; byte < 4; ++byte) {
    to[at + byte] = static_cast<std::uint8_t>(value >> (8U * byte));
  }
}

// Repairs the checksums that a bundle's header page and slots carry, by the
// format's layout rather than by the code that reads them.
void Mend(Bytes& file, bool header, bool slots) {
  if (file.size() < 4096) {
    return;
  }
  if (slots) {
    const std::uint64_t used = 24 + (std::uint64_t{Get16(file, 28)} * 88);
    for (std::uint64_t slot = 0; slot < 2; ++slot) {
      const std::uint64_t begin = Get32(file, 36) + (slot * Get32(file, 40));
      if (begin >= 4096 && begin + used <= file.size()) {
        const auto from = static_cast<std::size_t>(begin);
        const auto count = static_cast<std::size_t>(used - 4);
        Put32(file, from + count, bn::core::Crc32(std::span(file).subspan(from, count)));
      }
    }
  }
  if (header) {
    Put32(file, 4092, bn::core::Crc32(std::span(file).first(4092)));
  }
}

// Whether a slot carries the checksum of its own bytes, by the format's
// layout. The file must have a whole header page.
bool SlotIsWhole(const Bytes& file, std::uint64_t slot) {
  const std::uint64_t used = 24 + (std::uint64_t{Get16(file, 28)} * 88);
  const std::uint64_t begin = Get32(file, 36) + (slot * Get32(file, 40));
  if (begin + used > file.size()) {
    return false;
  }
  const auto from = static_cast<std::size_t>(begin);
  const auto count = static_cast<std::size_t>(used - 4);
  return Get32(file, from + count) == bn::core::Crc32(std::span(file).subspan(from, count));
}

// Where a slot begins, by the format's layout.
std::size_t SlotBegins(const Bytes& file, std::uint64_t slot) {
  return static_cast<std::size_t>(Get32(file, 36) + (slot * Get32(file, 40)));
}

// Whether the values in a slot that is whole are those that a slot of this
// bundle can have, by the format's layout.
bool SlotIsValid(const Bytes& file, std::uint64_t slot) {
  const std::size_t begin = SlotBegins(file, slot);
  const std::uint32_t documents = Get16(file, 28);
  const std::uint32_t dataBegin = Get32(file, 44);
  const std::uint32_t dataEnd = Get32(file, begin + 12);
  if (!std::equal(file.begin() + static_cast<std::ptrdiff_t>(begin),
                  file.begin() + static_cast<std::ptrdiff_t>(begin + 4), "BNSL") ||
      Get32(file, begin + 8) != 24 + (documents * 88) || Get16(file, begin + 16) != documents ||
      Get16(file, begin + 18) != 88 || dataEnd < dataBegin || dataEnd > file.size() || dataEnd % 512 != 0) {
    return false;
  }
  for (std::size_t chapter = 0; chapter < documents; ++chapter) {
    const std::size_t at = begin + 20 + (chapter * 88);
    const std::uint64_t segment = Get32(file, at + 4);
    const std::uint64_t bytes = Get32(file, at + 8);
    const bool placed = segment >= dataBegin && segment % 512 == 0 && segment + bytes <= dataEnd &&
                        std::uint64_t{Get32(file, at + 12)} + Get32(file, at + 16) <= bytes;
    if (file[at] > 5 || (bytes != 0 && !placed)) {
      return false;
    }
  }
  return true;
}

// The totals of the records in a slot, by the format's layout.
BundleTotals TotalsIn(const Bytes& file, std::uint64_t slot) {
  BundleTotals totals;
  const std::size_t documents = Get16(file, 28);
  for (std::size_t chapter = 0; chapter < documents; ++chapter) {
    const std::size_t at = SlotBegins(file, slot) + 20 + (chapter * 88);
    // Not imported, or only its start.
    const bool toImport = file[at] == 0 || file[at] == 5;
    totals.notImported += toImport ? 1 : 0;
    totals.characters += toImport ? 0 : Get32(file, at + 28);
    for (std::size_t i = 0; i < totals.classCharacters.size(); ++i) {
      totals.classCharacters[i] += Get32(file, at + 32 + (4 * i));
    }
  }
  return totals;
}

// Runs a piece of work to its end, and checks that each step does only what
// a step may do. Returns how many steps it took.
template <typename Step>
std::size_t Stepped(FakeStorage& storage, const Step& step, bool mayWrite) {
  std::size_t steps = 0;
  for (bool more = true; more; ++steps) {
    const std::size_t reads = storage.reads.size();
    const int writes = storage.writes;
    const int syncs = storage.syncs;
    more = step();
    BN_FUZZ_CHECK(storage.reads.size() <= reads + 1, "a step read storage more than once");
    BN_FUZZ_CHECK(storage.reads.size() == reads || storage.reads.back().size <= 4096, "a step read more than a page");
    BN_FUZZ_CHECK(storage.writes <= writes + (mayWrite ? 1 : 0), "a step wrote more than it may");
    BN_FUZZ_CHECK(storage.writes == writes || storage.written.back().size <= 4096, "a step wrote more than a page");
    BN_FUZZ_CHECK(storage.syncs <= syncs + (mayWrite ? 1 : 0), "a step synced more than it may");
    BN_FUZZ_CHECK(steps < 1'000'000, "the work did not end");
  }
  return steps;
}

// Checks what a chapter's record must satisfy in a bundle that opened.
void CheckRecord(const Bundle& bundle, const BundleChapter& record) {
  BN_FUZZ_CHECK(record.state <= ChapterState::kStarted, "a chapter in a state there is none of");
  if (record.segmentBytes != 0) {
    BN_FUZZ_CHECK(record.segmentOffset >= bundle.DataBegin(), "a segment before the segments begin");
    BN_FUZZ_CHECK(record.segmentOffset % 512 == 0, "a segment that begins part way through a sector");
    BN_FUZZ_CHECK(std::uint64_t{record.segmentOffset} + record.segmentBytes <= bundle.DataEnd(),
                  "a segment past where the segments end");
    BN_FUZZ_CHECK(std::uint64_t{record.directoryOffset} + record.directoryBytes <= record.segmentBytes,
                  "a directory out of its segment");
  }
}

// Where the slots begin, and how long each is.
struct Slots {
  std::uint32_t at = 0;
  std::uint32_t bytes = 0;
};

// Which slot, 0 or 1, a commit wrote, and in `pages` which of its pages, in
// the order it wrote them: from the writes it made before `end`, where the
// segments ended before it. Checks that it wrote to one slot only, whole
// pages within that slot, and nothing over the header or the tables.
std::size_t SlotWritten(const FakeStorage& storage, const Slots& slots, std::uint32_t end,
                        std::vector<std::size_t>& pages) {
  std::size_t written = 2;
  pages.clear();
  for (const FakeStorage::ReadCall& write : storage.written) {
    if (write.offset >= end) {
      continue;
    }
    BN_FUZZ_CHECK(write.offset >= slots.at, "a commit wrote over the header or the tables");
    const std::size_t slot = (write.offset - slots.at) / slots.bytes;
    BN_FUZZ_CHECK(written == 2 || written == slot, "a commit wrote to both slots");
    BN_FUZZ_CHECK(std::uint64_t{write.offset} + write.size <= slots.at + (std::uint64_t{slot + 1} * slots.bytes),
                  "a commit wrote over the end of a slot");
    const std::size_t into = write.offset - slots.at - (slot * slots.bytes);
    BN_FUZZ_CHECK(into % 4096 == 0 && write.size == 4096, "a commit wrote part of a page of a slot");
    written = slot;
    pages.push_back(into / 4096);
  }
  BN_FUZZ_CHECK(written < 2, "a commit wrote no slot");
  return written;
}

// The pages of a slot, in order, in which a commit of chapter `later` after
// a commit of chapter `earlier` changes the slot, by the format's layout:
// the first, with the sequence number; those that hold either record; and
// the last, with the checksum.
std::vector<std::size_t> PagesThatChange(std::size_t documents, std::size_t earlier, std::size_t later) {
  std::vector<std::size_t> pages = {0, (24 + (documents * 88) - 4) / 4096};
  for (const std::size_t each : {earlier, later}) {
    pages.push_back((20 + (each * 88)) / 4096);
    pages.push_back((20 + (each * 88) + 87) / 4096);
  }
  std::ranges::sort(pages);
  pages.erase(std::ranges::unique(pages).begin(), pages.end());
  return pages;
}

// Checks that the file, with the first byte of the slot that a commit wrote
// changed, opens as the bundle it was before that commit: with `sequence`,
// with the segments ending at `end`, and with `records`. So the commit left
// the other slot as it was.
void CheckOtherSlotStands(FakeStorage& storage, const Slots& slots, std::size_t written, std::uint32_t sequence,
                          std::uint32_t end, const std::vector<BundleChapter>& records) {
  Bytes earlier = storage.Contents(kPath);
  earlier[slots.at + (written * slots.bytes)] ^= 0xFFU;
  storage.Put("/earlier", earlier);
  alignas(4) std::array<std::uint8_t, 4096> otherBuffer{};
  alignas(4) std::array<std::uint8_t, 4096> otherPage{};
  BlockFile other(otherBuffer);
  BN_FUZZ_CHECK(other.Open(storage, "/earlier", OpenMode::kRead) == StorageStatus::kOk, "the copy did not open");
  Bundle was(otherPage);
  BN_FUZZ_CHECK(was.Open(other) == BundleStatus::kOk, "a commit wrote over the slot in force");
  BN_FUZZ_CHECK(was.Sequence() == sequence && was.DataEnd() == end, "the slot left standing is not the one in force");
  for (std::size_t each = 0; each < records.size(); ++each) {
    BN_FUZZ_CHECK(was.ReadChapter(each) == records[each], "the slot left standing has a chapter otherwise than it was");
  }
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  bn::fuzz::Input input(data, size);
  const unsigned choices = input.Byte();
  // The file: zeros of the stated length, and then whatever the pieces put
  // in it.
  Bytes given(std::size_t{input.Number16()} * 4);
  for (;;) {
    const std::size_t at = std::size_t{input.Number16()} * 4;
    const std::span<const std::uint8_t> piece = input.Take(input.Number16());
    if (piece.empty()) {
      break;
    }
    if (given.size() < at + piece.size()) {
      given.resize(at + piece.size());
    }
    std::ranges::copy(piece, given.begin() + static_cast<std::ptrdiff_t>(at));
  }
  Mend(given, (choices & 1U) != 0, (choices & 2U) != 0);

  FakeStorage storage;
  BN_FUZZ_CHECK(storage.Start() == StorageStatus::kOk, "the storage did not start");
  storage.Put(kPath, given);
  alignas(4) std::array<std::uint8_t, 4096> fileBuffer{};
  alignas(4) std::array<std::uint8_t, 4096> page{};
  BlockFile file(fileBuffer);
  BN_FUZZ_CHECK(file.Open(storage, kPath, OpenMode::kUpdate) == StorageStatus::kOk, "the file did not open");

  // A bundle given less than a page to work in opens nothing.
  const std::span<std::uint8_t> lessThanAPage = std::span(page).first(4095);
  Bundle cramped(lessThanAPage);
  BN_FUZZ_CHECK(cramped.Open(file) == BundleStatus::kMisused && !cramped.IsOpen(), "a bundle opened with no page");

  Bundle bundle(page);
  BN_FUZZ_CHECK(bundle.BeginOpen(file) == BundleStatus::kOk, "opening did not begin");
  const std::size_t steps = Stepped(storage, [&bundle] { return bundle.Step(); }, false);
  BN_FUZZ_CHECK(steps <= 4 + (2 * ((given.size() / 4096) + 1)), "opening took more steps than the file has pages for");
  const BundleStatus opened = bundle.Status();
  BN_FUZZ_CHECK(opened == BundleStatus::kOk || opened == BundleStatus::kNotBundle ||
                    opened == BundleStatus::kOtherVersion || opened == BundleStatus::kDamaged,
                "opening ended in a status it should not");
  BN_FUZZ_CHECK(bundle.IsOpen() == (opened == BundleStatus::kOk), "open, and not opened; or the other way");
  if (given.size() < 4096 || !std::equal(given.begin(), given.begin() + 4, "BNBK")) {
    BN_FUZZ_CHECK(opened == BundleStatus::kNotBundle, "a file that does not begin as a bundle was taken for one");
  }
  if (opened == BundleStatus::kOk) {
    BN_FUZZ_CHECK(Get32(given, 4092) == bn::core::Crc32(std::span(given).first(4092)),
                  "a bundle opened whose header page fails its checksum");
    BN_FUZZ_CHECK(SlotIsWhole(given, 0) || SlotIsWhole(given, 1),
                  "a bundle opened with no slot that passes its checksum");
  }
  // Which slot is in force: 2 for neither.
  std::uint64_t inForce = 2;
  for (std::uint64_t slot = 0; opened == BundleStatus::kOk && slot < 2; ++slot) {
    if (SlotIsWhole(given, slot) && SlotIsValid(given, slot) &&
        (inForce == 2 || Get32(given, SlotBegins(given, slot) + 4) > Get32(given, SlotBegins(given, inForce) + 4))) {
      inForce = slot;
    }
  }
  BundleChapter record;
  if (opened != BundleStatus::kOk) {
    BN_FUZZ_CHECK(bundle.ReadChapter(0) == std::unexpected(BundleStatus::kMisused),
                  "a record was had of a file not open");
    BN_FUZZ_CHECK(bundle.BeginCommit(0, record) == BundleStatus::kMisused, "a file not open took a chapter");
    return 0;
  }

  BN_FUZZ_CHECK(inForce < 2, "a bundle opened with no slot that is whole and holds what a slot can hold");
  const std::size_t slotBegins = SlotBegins(given, inForce);
  BN_FUZZ_CHECK(bundle.Sequence() == Get32(given, slotBegins + 4) && bundle.DataEnd() == Get32(given, slotBegins + 12),
                "the sequence number or the segments' end is not that of the slot with the higher number");
  BN_FUZZ_CHECK(bundle.Totals() == TotalsIn(given, inForce), "the totals are not those of the slot's records");

  // Where things are.
  const std::size_t documents = bundle.Book().documents;
  std::uint64_t end = 4096;
  for (std::size_t table = 0; table < bn::epub::kBundleTables; ++table) {
    const Bundle::Place place = bundle.Table(static_cast<BundleTable>(table));
    BN_FUZZ_CHECK(place.offset == end, "a table does not follow the one before");
    end += place.bytes;
  }
  const std::uint64_t slots = std::uint64_t{bn::epub::BundleSlotBytes(documents)} * 2;
  BN_FUZZ_CHECK(end + slots <= bundle.DataBegin(), "the tables and the slots run into the segments");
  BN_FUZZ_CHECK(bundle.DataBegin() <= bundle.DataEnd() && bundle.DataEnd() <= given.size(),
                "the segments do not end within the file");
  BN_FUZZ_CHECK(bundle.DataEnd() % 512 == 0, "the segments end part way through a sector");
  BN_FUZZ_CHECK(bundle.IsOf(Get32(given, 12), Get32(given, 16), Get32(given, 20)), "it is not of the EPUB it says");
  BN_FUZZ_CHECK(!bundle.IsOf(Get32(given, 12) + 1, Get32(given, 16), Get32(given, 20)), "it is of an EPUB of any size");

  // Reads a table's first bytes and its last, and checks that no byte past
  // them can be read.
  for (std::size_t table = 0; table < bn::epub::kBundleTables; ++table) {
    const Bundle::Place place = bundle.Table(static_cast<BundleTable>(table));
    std::array<std::uint8_t, 7> some{};
    const std::size_t count = std::min<std::size_t>(some.size(), place.bytes);
    const std::span<std::uint8_t> got = std::span(some).first(count);
    for (const std::uint32_t from : {std::uint32_t{0}, place.bytes - static_cast<std::uint32_t>(count)}) {
      BN_FUZZ_CHECK(bundle.ReadTable(static_cast<BundleTable>(table), from, got) == BundleStatus::kOk,
                    "some of a table could not be read");
      BN_FUZZ_CHECK(std::equal(got.begin(), got.end(), given.begin() + place.offset + from),
                    "what was read of a table is not what the file holds");
    }
    BN_FUZZ_CHECK(bundle.ReadTable(static_cast<BundleTable>(table), place.bytes, std::span(some).first(1)) ==
                      BundleStatus::kMisused,
                  "a byte past a table's end was read");
  }

  // The contents, with the chapter that the target commits as the one whose
  // entry the index finds.
  const Bundle::Place contents = bundle.Table(BundleTable::kContents);
  bn::fuzz::CheckContents(bundle, std::span(given).subspan(contents.offset, contents.bytes), (choices >> 4U) & 15U);

  // The book's strings, each a two-byte length followed by its bytes, each
  // truncated to a room of 23 bytes.
  const Bundle::Place strings = bundle.Table(BundleTable::kStrings);
  std::uint64_t stringAt = 0;  // Where the next string's length is.
  bool past = false;           // A length has gone past the table's end.
  for (std::size_t which = 0; which < bn::epub::kBundleStrings; ++which) {
    std::uint64_t length = 0;
    past = past || stringAt + 2 > strings.bytes;
    if (!past) {
      length = Get16(given, static_cast<std::size_t>(strings.offset + stringAt));
      stringAt += 2;
      past = stringAt + length > strings.bytes;
    }
    std::array<std::uint8_t, 23> room{};
    const std::size_t reads = storage.reads.size();
    const std::expected<std::string_view, BundleStatus> read =
        bundle.ReadString(static_cast<BundleString>(which), room);
    BN_FUZZ_CHECK(storage.reads.size() <= reads + 10, "a string took more than ten reads of storage");
    if (past) {
      BN_FUZZ_CHECK(read == std::unexpected(BundleStatus::kDamaged), "a string past the table's end was read");
      continue;
    }
    const std::size_t kept = std::min<std::size_t>(length, room.size());
    BN_FUZZ_CHECK(
        read && read->size() == kept && static_cast<const void*>(read->data()) == static_cast<const void*>(room.data()),
        "a string was not read, or not as much of it as there is room for");
    const std::string_view text = *read;
    BN_FUZZ_CHECK(
        std::equal(text.begin(), text.end(), given.begin() + static_cast<std::ptrdiff_t>(strings.offset + stringAt),
                   [](char got, std::uint8_t held) { return static_cast<std::uint8_t>(got) == held; }),
        "a string is not what the table holds");
    stringAt += length;
  }
  BN_FUZZ_CHECK(bundle.IsOpen(), "reading the strings closed the bundle");

  // The records.
  std::vector<BundleChapter> before;
  for (std::size_t chapter = 0; chapter < std::min(documents, kLookedAt); ++chapter) {
    const std::expected<BundleChapter, BundleStatus> read = bundle.ReadChapter(chapter);
    BN_FUZZ_CHECK(read.has_value(), "a chapter's record could not be read");
    record = *read;
    CheckRecord(bundle, record);
    std::array<std::uint8_t, bn::epub::kBundleChapterBytes> stored{};
    bn::epub::StoreBundleChapter(record, stored);
    const std::size_t recordAt = slotBegins + 20 + (chapter * stored.size());
    BN_FUZZ_CHECK(std::equal(stored.begin(), stored.end(), given.begin() + static_cast<std::ptrdiff_t>(recordAt)),
                  "a chapter's record is not the one in the slot in force");
    before.push_back(record);
  }
  BN_FUZZ_CHECK(bundle.ReadChapter(documents) == std::unexpected(BundleStatus::kMisused),
                "a record past the last was read");
  if (documents != 0) {
    BN_FUZZ_CHECK(bundle.ReadSpine(0).has_value(), "the first document's record could not be read");
    BN_FUZZ_CHECK(bundle.ReadSpine(documents - 1).has_value(), "nor the last's");
  }
  BN_FUZZ_CHECK(bundle.ReadSpine(documents) == std::unexpected(BundleStatus::kMisused),
                "a document past the last was read");
  const std::size_t pictures = bundle.Book().pictures;
  if (pictures != 0) {
    BN_FUZZ_CHECK(bundle.ReadPicture(pictures - 1).has_value(), "the last picture's record could not be read");
  }
  BN_FUZZ_CHECK(bundle.ReadPicture(pictures) == std::unexpected(BundleStatus::kMisused),
                "a picture past the last was read");

  // Checks the tables against their checksums.
  for (std::size_t table = 0; table < bn::epub::kBundleTables; ++table) {
    const Bundle::Place place = bundle.Table(static_cast<BundleTable>(table));
    BN_FUZZ_CHECK(bundle.BeginCheck(static_cast<BundleTable>(table)) == BundleStatus::kOk, "a check did not begin");
    const std::size_t took = Stepped(storage, [&bundle] { return bundle.Step(); }, false);
    BN_FUZZ_CHECK(took <= (place.bytes / 4096) + 2, "a check took more steps than the table has pages for");
    const bool whole = bn::core::Crc32(std::span(given).subspan(place.offset, place.bytes)) == place.checksum;
    BN_FUZZ_CHECK(bundle.Status() == (whole ? BundleStatus::kOk : BundleStatus::kDamaged),
                  "a table was not found as it is");
    BN_FUZZ_CHECK(bundle.IsOpen(), "a check closed the bundle");
  }

  // Commits a chapter.
  if (documents == 0) {
    return 0;
  }
  constexpr std::array<std::uint32_t, 4> kSegmentBytes = {0, 1, 512, 700};
  const std::uint32_t segmentBytes = kSegmentBytes[(choices >> 2U) & 3U];
  const std::size_t chapter = ((choices >> 4U) & 15U) % std::min(documents, kLookedAt);
  BundleChapter added;
  added.state = segmentBytes == 0 ? ChapterState::kRefused : ChapterState::kStarted;
  added.reason = 9;
  added.characters = 4321;
  added.classCharacters = {1, 2, 3, 4, 5, 6};
  const std::uint32_t at = bundle.DataEnd();
  if (segmentBytes != 0) {
    added.segmentOffset = at;
    added.segmentBytes = segmentBytes;
    added.directoryOffset = segmentBytes - 1;
    added.directoryBytes = 1;
    const Bytes segment(segmentBytes, 0xA5);
    BN_FUZZ_CHECK(file.Seek(at) && file.Write(segment), "the segment could not be written");
  }
  const std::uint32_t sequence = bundle.Sequence();
  const BundleStatus began = bundle.BeginCommit(chapter, added);
  if (began == BundleStatus::kTooBig) {
    BN_FUZZ_CHECK(sequence == 0xFFFFFFFFU, "a commit was too big, with sequence numbers to spare");
    return 0;
  }
  BN_FUZZ_CHECK(began == BundleStatus::kOk, "a commit did not begin");
  storage.written.clear();
  const std::size_t pages = bn::epub::BundleSlotBytes(documents) / 4096;
  const std::size_t took = Stepped(storage, [&bundle] { return bundle.Step(); }, true);
  BN_FUZZ_CHECK(took <= pages + 3, "a commit took more steps than the slot has pages for");
  BN_FUZZ_CHECK(bundle.Status() == BundleStatus::kOk, "a commit failed, on storage that did not");
  // The commit wrote past the old end of the segments, and to one slot,
  // which was not the slot in force. With the slot it wrote damaged, the
  // file is the bundle it was before, with every chapter unchanged.
  const Slots layout{.at = Get32(given, 36), .bytes = bn::epub::BundleSlotBytes(documents)};
  std::vector<std::size_t> wrote;
  const std::size_t written = SlotWritten(storage, layout, at, wrote);
  BN_FUZZ_CHECK(wrote.size() == pages, "the first commit after opening did not write every page of the slot");
  CheckOtherSlotStands(storage, layout, written, sequence, at, before);
  const std::uint32_t newEnd = segmentBytes == 0 ? at : at + (((segmentBytes + 511) / 512) * 512);
  BN_FUZZ_CHECK(bundle.DataEnd() == newEnd, "the segments do not end where the chapter's last sector does");
  std::vector<BundleChapter> after = before;
  after[chapter] = added;

  // Commits a second chapter: refused, if the first had a segment, and with
  // a segment of 700 bytes if not. This commit writes only the pages in
  // which the two slots will differ: the first and the last, and the page or
  // two that hold each of the two chapters' records. For the first chapter,
  // the second's record lies across the slot's first two pages.
  const std::size_t second = (chapter + 46) % std::min(documents, kLookedAt);
  const std::uint32_t secondBytes = segmentBytes == 0 ? 700 : 0;
  BundleChapter next;
  next.state = secondBytes == 0 ? ChapterState::kRefused : ChapterState::kWhole;
  next.reason = 4;
  next.characters = 1234;
  next.classCharacters = {6, 5, 4, 3, 2, 1};
  if (secondBytes != 0) {
    next.segmentOffset = newEnd;
    next.segmentBytes = secondBytes;
    next.directoryBytes = 2;
    const Bytes segment(secondBytes, 0x5A);
    BN_FUZZ_CHECK(file.Seek(newEnd) && file.Write(segment), "the second segment could not be written");
  }
  const BundleStatus beganAgain = bundle.BeginCommit(second, next);
  std::uint32_t lastEnd = newEnd;
  if (beganAgain == BundleStatus::kTooBig) {
    BN_FUZZ_CHECK(sequence + 1 == 0xFFFFFFFFU, "a second commit was too big, with sequence numbers to spare");
  } else {
    BN_FUZZ_CHECK(beganAgain == BundleStatus::kOk, "a second commit did not begin");
    storage.written.clear();
    const std::size_t tookAgain = Stepped(storage, [&bundle] { return bundle.Step(); }, true);
    BN_FUZZ_CHECK(bundle.Status() == BundleStatus::kOk, "a second commit failed, on storage that did not");
    std::vector<std::size_t> wroteAgain;
    const std::size_t writtenAgain = SlotWritten(storage, layout, newEnd, wroteAgain);
    BN_FUZZ_CHECK(writtenAgain != written, "a second commit wrote the slot that the first had written");
    std::ranges::sort(wroteAgain);
    BN_FUZZ_CHECK(wroteAgain == PagesThatChange(documents, chapter, second),
                  "a second commit wrote other pages than those that change");
    BN_FUZZ_CHECK(wroteAgain.size() <= 6, "a second commit wrote more than six pages");
    BN_FUZZ_CHECK(tookAgain <= wroteAgain.size() + 3, "a second commit took more steps than the pages it wrote");
    CheckOtherSlotStands(storage, layout, writtenAgain, sequence + 1, newEnd, after);
    after[second] = next;
    lastEnd = secondBytes == 0 ? newEnd : newEnd + 1024;
    BN_FUZZ_CHECK(bundle.DataEnd() == lastEnd, "the segments do not end where the second chapter's last sector does");
    BN_FUZZ_CHECK(SlotIsWhole(storage.Contents(kPath), writtenAgain), "a second commit wrote a slot that is not whole");
  }
  const BundleTotals said = bundle.Totals();

  // Opens the bundle again from the card, and finds the chapters again.
  bundle.Close();
  BN_FUZZ_CHECK(file.Open(storage, kPath, OpenMode::kRead) == StorageStatus::kOk, "the file did not open again");
  BN_FUZZ_CHECK(bundle.Open(file) == BundleStatus::kOk, "the bundle did not open after a commit");
  BN_FUZZ_CHECK(bundle.Sequence() == sequence + (beganAgain == BundleStatus::kOk ? 2 : 1),
                "not the sequence number that follows the commits");
  BN_FUZZ_CHECK(bundle.DataEnd() == lastEnd, "the segments end elsewhere once opened again");
  BN_FUZZ_CHECK(bundle.Totals() == said, "the chapters come to something else once opened again");
  for (std::size_t other = 0; other < after.size(); ++other) {
    const std::expected<BundleChapter, BundleStatus> read = bundle.ReadChapter(other);
    BN_FUZZ_CHECK(read.has_value(), "a record could not be read after a commit");
    BN_FUZZ_CHECK(*read == after[other], "a record is not as it was, or as committed");
  }
  const Bytes& now = storage.Contents(kPath);
  if (segmentBytes != 0) {
    BN_FUZZ_CHECK(
        std::all_of(now.begin() + at, now.begin() + at + segmentBytes, [](std::uint8_t byte) { return byte == 0xA5; }),
        "the segment is not what was written");
    BN_FUZZ_CHECK(
        std::all_of(now.begin() + at + segmentBytes, now.begin() + newEnd, [](std::uint8_t byte) { return byte == 0; }),
        "the rest of the segment's last sector is not nothing");
  }
  if (lastEnd != newEnd) {
    BN_FUZZ_CHECK(std::all_of(now.begin() + newEnd, now.begin() + newEnd + secondBytes,
                              [](std::uint8_t byte) { return byte == 0x5A; }),
                  "the second segment is not what was written");
  }
  return 0;
}
