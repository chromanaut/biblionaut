// The fuzz target for the ZIP reader (epub/zip.h) and for a book's files
// (ZipBookFiles in epub/book_files.h).
//
// The input:
//
//   byte 0   bits 0 to 2: how many bytes of an entry each call requests
//   the rest a ZIP file, or arbitrary bytes
//
// The target opens the file and walks its directory. It then takes the first
// kEntriesRead entries, finds each by name, and reads each until the entry ends
// or the target has read kMostOutput bytes in all. It also opens each as a
// book's file, by its position and by its name. The target checks that:
//
//   - every call returns a status that it may return;
//   - each call stays within its bound on reads of storage: 19 to open the ZIP
//     file, 2 per opening step, 2 for the first directory entry,
//     none for later entries in that step, 2 to open an entry,
//     2 per search or open step by name or position, and
//     MostStorageFor() (fuzz_book.h) to read from an entry;
//   - the directory has at most as many entries as the file states, and exactly
//     that many if the walk reaches its end;
//   - a search finds an entry only by the name that the directory gives the
//     entry, in any case of its ASCII letters. It never reports a name in the
//     directory as missing;
//   - a search in steps (FindStep()) takes at most one step more than the
//     directory has entries;
//   - an entry returns no more bytes than the directory states. An entry that
//     ZipEntryReader accepts returned exactly that many, with the checksum in
//     the directory, which zlib computes again. A failed entry stays failed;
//   - a file opened by its position has the path in the entry's own header,
//     truncated to the room for it. The file opens if and only if the whole
//     path fits and the entry can be opened.

#include <zlib.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/text.h"
#include "epub/book_files.h"
#include "epub/zip.h"
#include "fuzz_book.h"
#include "fuzz_support.h"

namespace {

using bn::epub::ZipArchive;
using bn::epub::ZipEntry;
using bn::epub::ZipStatus;

// How many of a file's entries the target finds and reads. It only walks past
// the others in the directory.
constexpr std::size_t kEntriesRead = 8;
// The longest name that the target keeps.
constexpr std::size_t kLongestName = 256;

// The target stops reading a file's entries after this much output in all,
// because a compressed entry of a few KB can produce megabytes.
constexpr std::size_t kMostOutput = 524288;
// How many calls, for all entries together, the target makes with the size that
// the input chooses, before it continues with kLargePiece.
constexpr std::size_t kCallsInSmallPieces = 4096;
constexpr std::size_t kLargePiece = 4096;

constexpr std::array<std::size_t, 8> kPieces = {1, 2, 7, 100, 1000, 1024, 4096, 5000};

struct Kept {
  ZipEntry entry;
  std::array<char, kLongestName> name{};
};

bool SameEntry(const ZipEntry& a, const ZipEntry& b) {
  return a.headerOffset == b.headerOffset && a.compressedSize == b.compressedSize && a.size == b.size &&
         a.crc32 == b.crc32 && a.method == b.method && a.flags == b.flags && a.nameLength == b.nameLength;
}

// Returns whether the directory gives `entry` the name `name`, in any case of
// its ASCII letters. `listed` is what the target's walk of the directory found.
bool HasEntryNamed(const std::vector<Kept>& listed, const ZipEntry& entry, std::string_view name) {
  return std::ranges::any_of(listed, [&entry, name](const Kept& one) {
    return one.entry.headerOffset == entry.headerOffset && one.entry.compressedSize == entry.compressedSize &&
           one.entry.size == entry.size && one.entry.crc32 == entry.crc32 && one.entry.method == entry.method &&
           one.entry.flags == entry.flags && one.entry.nameLength == name.size() &&
           bn::core::SameButForCase(std::string_view(one.name.data(), one.entry.nameLength), name);
  });
}

// Searches for `name` in steps, and checks each step against its bound. Returns
// the status with which the search ended.
ZipStatus FindInSteps(const bn::fuzz::Book& book, ZipArchive& archive, std::string_view name, ZipEntry& entry) {
  ZipArchive::Search search;
  for (std::uint32_t steps = 0;; ++steps) {
    // Every step that leaves more to do has examined at least one record.
    BN_FUZZ_CHECK(steps <= archive.EntryCount(), "a search took more steps than the directory has entries");
    const std::size_t mark = book.Mark();
    const ZipStatus status = archive.FindStep(name, search, entry);
    BN_FUZZ_CHECK(book.ReadsSince(mark) <= 2, "a step of a search cost more than two reads of storage");
    if (status != ZipStatus::kMore) {
      return status;
    }
  }
}

// How much the target has read of a file's entries.
struct Work {
  std::size_t output = 0;
  std::size_t calls = 0;
};

// Reads one entry until it ends or fails, or the target reaches kMostOutput.
void ReadEntry(bn::fuzz::Book& book, const ZipEntry& entry, std::size_t chosenPiece, Work& work) {
  std::size_t mark = book.Mark();
  const ZipStatus opened = book.reader.Open(book.entries, entry);
  BN_FUZZ_CHECK(book.ReadsSince(mark) <= 2, "opening an entry cost more than two reads of storage");
  BN_FUZZ_CHECK(opened == ZipStatus::kOk || opened == ZipStatus::kDamaged || opened == ZipStatus::kUnsupported,
                "opening an entry gave a status it cannot give here");
  BN_FUZZ_CHECK(book.reader.Status() == opened, "an entry's reader does not say what opening it said");
  std::vector<std::uint8_t> room(std::max(chosenPiece, kLargePiece));
  if (opened != ZipStatus::kOk) {
    BN_FUZZ_CHECK(book.reader.Read(room) == bn::core::ByteSource::kError, "an entry that was refused was read");
    return;
  }

  std::uint32_t total = 0;
  uLong checksum = crc32(0L, Z_NULL, 0);
  while (work.output < kMostOutput) {
    // Each call writes into the end of the room, so that AddressSanitizer
    // reports a write past the end of the piece.
    const std::size_t pieceBytes = work.calls < kCallsInSmallPieces ? chosenPiece : kLargePiece;
    const std::span<std::uint8_t> piece = std::span(room).last(pieceBytes);
    ++work.calls;
    BN_FUZZ_CHECK(book.reader.Remaining() == entry.size - total,
                  "an entry's count of what is left is not what is left");
    mark = book.Mark();
    const std::ptrdiff_t read = book.reader.Read(piece);
    BN_FUZZ_CHECK(book.BytesSince(mark) <= bn::fuzz::MostStorageFor(pieceBytes),
                  "one call on an entry read more from storage than a call of its size may");
    if (read > 0) {
      BN_FUZZ_CHECK(static_cast<std::size_t>(read) <= pieceBytes, "a call gave more than it was asked for");
      BN_FUZZ_CHECK(static_cast<std::size_t>(read) <= entry.size - total,
                    "an entry gave more than the directory says it holds");
      total += static_cast<std::uint32_t>(read);
      work.output += static_cast<std::size_t>(read);
      checksum = crc32(checksum, piece.data(), static_cast<uInt>(read));
      continue;
    }
    if (read == 0) {
      BN_FUZZ_CHECK(book.reader.Finished() && book.reader.Status() == ZipStatus::kOk,
                    "an entry gave nothing more without having been read to its end and found sound");
      BN_FUZZ_CHECK(total == entry.size, "an entry was called sound without giving all the directory says it holds");
      BN_FUZZ_CHECK(static_cast<std::uint32_t>(checksum) == entry.crc32,
                    "an entry was called sound whose bytes do not have the directory's checksum");
    } else {
      BN_FUZZ_CHECK(read == bn::core::ByteSource::kError, "a call gave back a count below zero");
      BN_FUZZ_CHECK(!book.reader.Finished() && book.reader.Status() != ZipStatus::kOk &&
                        book.reader.Status() != ZipStatus::kEnd && book.reader.Status() != ZipStatus::kNotFound &&
                        book.reader.Status() != ZipStatus::kNotOpen && book.reader.Status() != ZipStatus::kNoWindow,
                    "an entry that failed does not say how, or says something that cannot be");
    }
    // The entry must stay in this state.
    const ZipStatus ended = book.reader.Status();
    BN_FUZZ_CHECK(book.reader.Read(piece) == read && book.reader.Status() == ended, "an entry that had ended went on");
    return;
  }
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  bn::fuzz::Input input(data, size);
  const std::size_t pieceBytes = kPieces[input.Byte() & 7U];
  bn::fuzz::Book book(input.Rest());

  ZipArchive archive;
  std::size_t mark = book.Mark();
  ZipStatus opened = ZipStatus::kMore;
  for (unsigned step = 0; opened == ZipStatus::kMore; ++step) {
    // Up to 65,536 starts, with a partial group at either end.
    BN_FUZZ_CHECK(step < 257, "search for the ZIP end record did not finish");
    BN_FUZZ_CHECK(!archive.IsOpen(), "archive open before its end record was found");
    const auto before = book.Mark();
    opened = archive.OpenStep(book.directory);
    BN_FUZZ_CHECK(book.ReadsSince(before) <= 2, "an opening step cost more than two reads");
  }
  BN_FUZZ_CHECK(book.ReadsSince(mark) <= 19, "opening a ZIP file cost more than nineteen reads of storage");
  ZipArchive::Cursor cursor;
  ZipEntry entry;
  std::array<char, kLongestName> name{};
  if (opened != ZipStatus::kOk) {
    BN_FUZZ_CHECK(opened == ZipStatus::kNotZip || opened == ZipStatus::kDamaged || opened == ZipStatus::kUnsupported,
                  "opening a ZIP file gave a status it cannot give here");
    BN_FUZZ_CHECK(!archive.IsOpen() && archive.EntryCount() == 0, "a file that was refused is open");
    BN_FUZZ_CHECK(archive.Next(cursor, entry, name) == ZipStatus::kNotOpen &&
                      archive.Find("mimetype") == std::unexpected(ZipStatus::kNotOpen),
                  "a file that was refused answers as if it were open");
    return 0;
  }

  // Walks the directory. `listed` receives every entry that the archive can
  // read and whose name fits, and `kept` the first kEntriesRead of them.
  std::vector<Kept> listed;
  std::vector<Kept> kept;
  std::uint32_t seen = 0;
  ZipStatus walked = ZipStatus::kOk;
  auto first = cursor;
  for (;;) {
    mark = book.Mark();
    if (!archive.CanReadInStep(first, cursor, name.size())) {
      first = cursor;
      BN_FUZZ_CHECK(archive.CanReadInStep(first, cursor, name.size()), "a directory step cannot start");
    }
    const std::uint32_t record = archive.RecordOffset(cursor);
    const bool starts = cursor.index == first.index;
    walked = archive.Next(cursor, entry, name);
    BN_FUZZ_CHECK(book.ReadsSince(mark) <= (starts ? 2U : 0U), "a directory step exceeded its read limit");
    BN_FUZZ_CHECK(cursor.index - first.index <= ZipArchive::kRecordsPerFindStep, "too many entries in one step");
    if (walked != ZipStatus::kOk && walked != ZipStatus::kUnsupported) {
      break;
    }
    const std::expected<ZipEntry, ZipStatus> again = archive.ReadEntry(record);
    BN_FUZZ_CHECK(walked == ZipStatus::kOk ? again && SameEntry(*again, entry) : again == std::unexpected(walked),
                  "an entry read again from its record is another");
    ++seen;
    BN_FUZZ_CHECK(seen <= archive.EntryCount(), "the directory gave more entries than the file says it has");
    if (walked == ZipStatus::kOk && entry.nameLength <= name.size()) {
      listed.push_back({.entry = entry, .name = name});
      if (kept.size() < kEntriesRead) {
        kept.push_back({.entry = entry, .name = name});
      }
    }
  }
  BN_FUZZ_CHECK(walked == ZipStatus::kEnd || walked == ZipStatus::kDamaged,
                "going through the directory gave a status it cannot give here");
  if (walked == ZipStatus::kEnd) {
    BN_FUZZ_CHECK(seen == archive.EntryCount(), "the directory ended before it had given every entry");
    BN_FUZZ_CHECK(archive.Next(cursor, entry, name) == ZipStatus::kEnd, "a directory that had ended went on");
  }

  Work work;
  for (const Kept& one : kept) {
    const std::string_view wanted(one.name.data(), one.entry.nameLength);
    const std::expected<ZipEntry, ZipStatus> found = archive.Find(wanted);
    // The entry exists, because the walk found it. The search can fail only at
    // a record that the archive cannot read, which may be an earlier entry of
    // the same name.
    BN_FUZZ_CHECK(found || found.error() == ZipStatus::kDamaged || found.error() == ZipStatus::kUnsupported,
                  "a name the directory has was looked for and not found");
    if (found) {
      BN_FUZZ_CHECK(found->nameLength == wanted.size(), "an entry was found by a name of another length");
      BN_FUZZ_CHECK(HasEntryNamed(listed, *found, wanted),
                    "an entry was found by a name the directory does not give it");
    }
    // The search in steps starts after the entry that Find() found, so it may
    // find another entry of that name, or fail at another record.
    ZipEntry stepped;
    const ZipStatus inSteps = FindInSteps(book, archive, wanted, stepped);
    BN_FUZZ_CHECK(inSteps == ZipStatus::kOk || inSteps == ZipStatus::kDamaged || inSteps == ZipStatus::kUnsupported,
                  "a name the directory has was looked for in steps and not found");
    BN_FUZZ_CHECK(inSteps != ZipStatus::kOk || stepped.nameLength == wanted.size(),
                  "an entry was found in steps by a name of another length");
    BN_FUZZ_CHECK(inSteps != ZipStatus::kOk || HasEntryNamed(listed, stepped, wanted),
                  "an entry was found in steps by a name the directory does not give it");
    // A search for the name with the case of each ASCII letter swapped must
    // also find an entry of that name, which may be another entry.
    std::string swapped(wanted);
    bn::fuzz::SwapAsciiCase(swapped);
    ZipEntry inAnyCase;
    const ZipStatus swappedFound = FindInSteps(book, archive, swapped, inAnyCase);
    BN_FUZZ_CHECK(swappedFound == ZipStatus::kOk || swappedFound == ZipStatus::kDamaged ||
                      swappedFound == ZipStatus::kUnsupported,
                  "a name the directory has was looked for in another case and not found");
    BN_FUZZ_CHECK(swappedFound != ZipStatus::kOk || HasEntryNamed(listed, inAnyCase, swapped),
                  "an entry was found by a name in another case that the directory does not give it in any case");

    std::array<char, kLongestName> local{};
    const std::expected<std::size_t, ZipStatus> own = bn::epub::ReadZipEntryName(book.entries, one.entry, local);
    const ZipStatus named = own ? ZipStatus::kOk : own.error();
    const std::size_t length = own.value_or(0);
    BN_FUZZ_CHECK(named == ZipStatus::kOk || named == ZipStatus::kDamaged,
                  "reading an entry's own name gave a status it cannot give here");
    (void)bn::fuzz::Touch(std::string_view(local.data(), std::min(length, local.size())));

    ReadEntry(book, one.entry, pieceBytes, work);

    // Opens the same entry as a book's file, by its position. The room for the
    // path is short, so that some paths do not fit.
    const ZipStatus alone = book.reader.Open(book.entries, one.entry);
    bn::epub::ZipBookFiles files(archive, book.entries, book.reader);
    std::array<char, 40> path{};
    std::size_t pathLength = SIZE_MAX;
    mark = book.Mark();
    const bn::core::ByteSource* const file = files.OpenAt(one.entry, path, pathLength);
    BN_FUZZ_CHECK(book.ReadsSince(mark) <= 2, "opening a file from its place took more than two reads");
    BN_FUZZ_CHECK(pathLength <= path.size(), "a file's path is said to be longer than the room given for it");
    if (named == ZipStatus::kOk) {
      BN_FUZZ_CHECK(pathLength == std::min(length, path.size()) &&
                        std::string_view(path.data(), pathLength) ==
                            std::string_view(local.data(), std::min({length, local.size(), path.size()})),
                    "a file opened from its place has another path than its own header gives");
    } else {
      BN_FUZZ_CHECK(pathLength == 0, "a file whose path could not be read has one");
    }
    BN_FUZZ_CHECK((file != nullptr) == (named == ZipStatus::kOk && length <= path.size() && alone == ZipStatus::kOk),
                  "a file was opened from its place that cannot be, or not opened that can");
    BN_FUZZ_CHECK((file != nullptr) == (files.Status() == ZipStatus::kOk),
                  "whether a file was opened from its place is not what the status says");
    BN_FUZZ_CHECK(file == nullptr || (file == &book.reader && book.reader.Remaining() == one.entry.size),
                  "a file opened from its place is not the entry at its start");
    // Opens a book's file by the same name too, which may find another entry of
    // that name.
    files.BeginOpen(wanted);
    bn::core::ByteSource* byName = nullptr;
    for (std::uint32_t steps = 0;; ++steps) {
      // Each search step examines a record. One last step can open the match.
      BN_FUZZ_CHECK(steps <= archive.EntryCount(), "opening a file exceeded the search and one header step");
      mark = book.Mark();
      const bool more = files.StepOpen(byName);
      BN_FUZZ_CHECK(book.ReadsSince(mark) <= 2, "a step of opening a file cost more than two reads of storage");
      BN_FUZZ_CHECK((files.Status() == ZipStatus::kMore) == more,
                    "whether an opening goes on is not what its status says");
      if (!more) {
        break;
      }
      BN_FUZZ_CHECK(byName == nullptr, "an opening that goes on gave a file");
    }
    BN_FUZZ_CHECK((byName != nullptr) == (files.Status() == ZipStatus::kOk),
                  "whether a file was opened by its name is not what the status says");
    BN_FUZZ_CHECK(byName != nullptr || files.Status() != ZipStatus::kNotFound || !found,
                  "a file whose name was found a moment ago is said not to be there");
  }
  // Searches in steps for a name that hardly any file has. Such a search
  // examines every record, unless the archive cannot read one.
  const ZipStatus missing = FindInSteps(book, archive, std::string_view("\x01 no such entry \x02"), entry);
  BN_FUZZ_CHECK(missing == ZipStatus::kNotFound || missing == ZipStatus::kOk || missing == ZipStatus::kDamaged ||
                    missing == ZipStatus::kUnsupported,
                "a search in steps gave a status it cannot give here");
  return 0;
}
