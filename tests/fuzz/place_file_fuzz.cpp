// The fuzz target for the file that stores a book's place
// (epub/place_file.h). The target reads a file from the card, saves a place
// over it and reads it again, and clamps the place it read to a chapter.
//
// The input:
//
//   byte 0   bit 0: the target repairs the first slot's magic, version and
//                   checksum, where the file is long enough to hold the slot
//            bit 1: the same for the second slot
//            bit 2: the search for the place's source finds a block that
//                   began where the place records
//            bit 3: the search for the place's source finds nothing
//   two bytes   how many blocks the chapter has
//   two bytes   which block the search for the source finds
//   two bytes   where that block began, unless bit 2 is set
//   the rest    the file's bytes
//
// What must hold, whatever the bytes are:
//
//   - reading ends in a place or a status. It reads storage once for each
//     slot that the file is long enough to hold, one slot at a time, writes
//     nothing, and leaves no file open;
//   - reading returns a place only if a slot is whole, which the target
//     works out from the format's layout (and zlib's CRC-32). The place is
//     that of the whole slot with the later number, counting around, or of
//     the first slot where neither is later. Reading returns no place if
//     neither slot is whole;
//   - saving a place over the file writes one whole slot where the format
//     specifies (the one that is not the newer whole one, or the first where
//     neither is), syncs once, and leaves the other slot unchanged. Reading
//     again returns that place. With the slot it wrote damaged, reading
//     returns what it returned before;
//   - the place read, clamped to a chapter of the given number of blocks,
//     lies in the chapter or at its end. Under its own rules it is in its
//     block or the chapter's last, the same number of characters into it.
//     Found by its source, it is in the block found, the same number of
//     characters into it, where that block began at the place's source;
//     otherwise it is at the start of a block.

#include <zlib.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <vector>

#include "core/storage.h"
#include "epub/place_file.h"
#include "epub/segment.h"
#include "fuzz_support.h"
#include "storage_fakes.h"

namespace {

using bn::epub::PlaceFile;
using bn::epub::PlaceInChapter;
using bn::epub::PlaceStatus;
using bn::epub::SavedPlace;
using bn::test::FakeStorage;
using Bytes = std::vector<std::uint8_t>;

const char* const kPath = "/places/book";
constexpr std::size_t kSlot = 512;
// The longest file the target uses: two slots, and some bytes after them.
constexpr std::size_t kMostBytes = 1536;

std::uint32_t U16(const Bytes& bytes, std::size_t at) { return bytes[at] | (std::uint32_t{bytes[at + 1]} << 8U); }
std::uint32_t U32(const Bytes& bytes, std::size_t at) { return U16(bytes, at) | (U16(bytes, at + 2) << 16U); }
std::uint32_t Crc(const Bytes& bytes, std::size_t from, std::size_t count) {
  return static_cast<std::uint32_t>(crc32(0, bytes.data() + from, static_cast<uInt>(count)));
}
void Put32(Bytes& bytes, std::size_t at, std::uint32_t value) {
  for (std::size_t i = 0; i < 4; ++i) {
    bytes[at + i] = static_cast<std::uint8_t>(value >> (8U * i));
  }
}

// What a slot holds, read at the offsets that the format specifies.
struct Slot {
  bool whole = false;
  std::uint32_t sequence = 0;
  SavedPlace place;
};

Slot SlotOf(const Bytes& bytes, std::size_t index) {
  Slot slot;
  const std::size_t at = index * kSlot;
  if (bytes.size() < at + kSlot) {
    return slot;
  }
  slot.whole = bytes[at] == 'B' && bytes[at + 1] == 'N' && bytes[at + 2] == 'P' && bytes[at + 3] == 'L' &&
               U16(bytes, at + 4) == 1 && U32(bytes, at + 508) == Crc(bytes, at, 508);
  slot.sequence = U32(bytes, at + 8);
  slot.place = SavedPlace{.epubBytes = U32(bytes, at + 12),
                          .epubModified = U32(bytes, at + 16),
                          .epubDirectoryChecksum = U32(bytes, at + 20),
                          .textRules = static_cast<std::uint16_t>(U16(bytes, at + 6)),
                          .chapter = U32(bytes, at + 24),
                          .block = U32(bytes, at + 28),
                          .into = U32(bytes, at + 32),
                          .source = U32(bytes, at + 36)};
  return slot;
}

// Returns the slot that reading must use: the whole one with the later
// number, which is ahead of the other by less than half the range of
// numbers, wrapping around from the largest to 0. Where neither is later,
// it returns the first, and where neither is whole, -1.
int Newer(const Bytes& bytes) {
  const Slot first = SlotOf(bytes, 0);
  const Slot second = SlotOf(bytes, 1);
  const std::uint64_t on = (std::uint64_t{second.sequence} + 0x100000000ULL - first.sequence) % 0x100000000ULL;
  if (second.whole && (!first.whole || (on != 0 && on < 0x80000000ULL))) {
    return 1;
  }
  return first.whole ? 0 : -1;
}

// Reads the place, and checks that reading requests from storage only what
// it may.
std::expected<SavedPlace, PlaceStatus> Read(FakeStorage& storage, PlaceFile& file) {
  const std::size_t size = storage.entries.at(kPath).data.size();
  storage.reads.clear();
  const int writes = storage.writes;
  const std::expected<SavedPlace, PlaceStatus> read = file.Read(kPath);
  BN_FUZZ_CHECK(read.has_value() || read.error() != PlaceStatus::kStoreFailed,
                "reading failed with storage that does not");
  BN_FUZZ_CHECK(storage.reads.size() == std::min<std::size_t>(size / kSlot, 2), "a read for each slot there is");
  for (const FakeStorage::ReadCall& call : storage.reads) {
    BN_FUZZ_CHECK(call.size == kSlot && call.offset % kSlot == 0, "a read of a slot");
  }
  BN_FUZZ_CHECK(storage.writes == writes, "reading wrote");
  BN_FUZZ_CHECK(storage.OpenCount() == 0, "a file was left open");
  return read;
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  bn::fuzz::Input input(data, size);
  const std::uint8_t choices = input.Byte();
  const std::uint32_t blocks = input.Number16();
  bn::epub::SegmentPlace found;
  found.found = (choices & 0x08U) == 0;
  found.block = input.Number16();
  found.source = input.Number16();
  const std::span<const std::uint8_t> rest = input.Rest();
  Bytes bytes(rest.begin(), rest.begin() + static_cast<std::ptrdiff_t>(std::min(rest.size(), kMostBytes)));
  for (std::size_t index = 0; index < 2; ++index) {
    const std::size_t at = index * kSlot;
    if ((choices & (1U << index)) != 0 && bytes.size() >= at + kSlot) {
      bytes[at] = 'B';
      bytes[at + 1] = 'N';
      bytes[at + 2] = 'P';
      bytes[at + 3] = 'L';
      bytes[at + 4] = 1;
      bytes[at + 5] = 0;
      Put32(bytes, at + 508, Crc(bytes, at, 508));
    }
  }

  FakeStorage storage;
  BN_FUZZ_CHECK(storage.Start() == bn::core::StorageStatus::kOk, "the storage would not start");
  storage.Put(kPath, bytes);
  PlaceFile file(storage);

  // Read.
  const std::expected<SavedPlace, PlaceStatus> read = Read(storage, file);
  const int newer = Newer(bytes);
  if (newer < 0) {
    BN_FUZZ_CHECK(read == std::unexpected(PlaceStatus::kNone), "a place where no slot is whole");
  } else {
    BN_FUZZ_CHECK(read.has_value(), "no place where a slot is whole");
    BN_FUZZ_CHECK(*read == SlotOf(bytes, static_cast<std::size_t>(newer)).place, "not the newer slot's place");
  }

  // Clamps the place to a chapter.
  if (read.has_value()) {
    const SavedPlace& place = *read;
    const PlaceInChapter own = bn::epub::PlaceUnderItsRules(place, blocks);
    if (blocks == 0) {
      BN_FUZZ_CHECK(own == PlaceInChapter{}, "a place in a chapter of no blocks");
    } else {
      BN_FUZZ_CHECK(own.block == std::min(place.block, blocks - 1) && own.into == place.into,
                    "not its block, or the chapter's last");
    }
    if ((choices & 0x04U) != 0) {
      found.source = place.source;
    }
    const PlaceInChapter bySource = bn::epub::PlaceFromSource(place, found, blocks);
    BN_FUZZ_CHECK(bySource.block <= blocks, "past the chapter's end");
    BN_FUZZ_CHECK(bySource.into == 0 || bySource.into == place.into, "so far into a block that is not its own");
    if (found.found && found.block < blocks && found.source == place.source) {
      BN_FUZZ_CHECK(bySource.block == found.block && bySource.into == place.into, "not the block found");
    }
  }

  // Saves a place over the file, and reads it again.
  SavedPlace saved = read.value_or(SavedPlace{});
  saved.chapter += 1;
  saved.into ^= 0x55U;
  storage.written.clear();
  const int syncs = storage.syncs;
  BN_FUZZ_CHECK(file.Write(kPath, saved) == PlaceStatus::kOk, "saving failed with storage that does not");
  const std::size_t slot = newer == 0 ? 1 : 0;
  BN_FUZZ_CHECK(
      storage.written.size() == 1 && storage.written[0].offset == slot * kSlot && storage.written[0].size == kSlot,
      "not one write of the slot the format says");
  BN_FUZZ_CHECK(storage.syncs == syncs + 1, "not one sync");
  BN_FUZZ_CHECK(storage.OpenCount() == 0, "a file was left open");
  const Bytes after = storage.entries.at(kPath).durable;
  const std::size_t other = 1 - slot;
  if (bytes.size() >= (other + 1) * kSlot) {
    BN_FUZZ_CHECK(std::equal(bytes.begin() + static_cast<std::ptrdiff_t>(other * kSlot),
                             bytes.begin() + static_cast<std::ptrdiff_t>((other + 1) * kSlot),
                             after.begin() + static_cast<std::ptrdiff_t>(other * kSlot)),
                  "the other slot was changed");
  }
  const Slot written = SlotOf(after, slot);
  BN_FUZZ_CHECK(written.whole && written.place == saved, "the slot written is not the place");
  BN_FUZZ_CHECK(Read(storage, file) == saved, "the place saved is not read");

  // Damages the slot written, as a power loss during the write could.
  Bytes spoilt = after;
  spoilt[slot * kSlot + 40] ^= 0x01U;
  storage.Put(kPath, spoilt);
  BN_FUZZ_CHECK(Read(storage, file) == read, "a spoiled save changed what is read");
  return 0;
}
