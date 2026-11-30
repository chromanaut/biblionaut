// The fuzz target for the file of a book's place (epub/place_file.h): a
// file the card holds, read, saved over, and read again; and the place it
// gives, held to a chapter.
//
// What it is given:
//
//   byte 0   bit 0: the first slot's magic, version and checksum are
//                   mended, where the file is long enough to have it
//            bit 1: the same for the second slot
//            bit 2: the place looking for its source finds began where it
//                   says
//            bit 3: looking for its source finds nothing
//   two bytes   how many blocks the chapter has
//   two bytes   which block looking for its source finds
//   two bytes   where that block began, unless bit 2 says
//   the rest    the file's bytes
//
// What has to hold, whatever the bytes are:
//
//   - reading ends in a status, with a read of storage for each slot the
//     file is long enough to hold, of a slot each, no write, and nothing
//     left open;
//   - it gives a place only if a slot is whole, worked out here from where
//     the format puts what (and zlib's CRC-32), and then the place of the
//     whole slot with the later number, counting round, the first where
//     neither is later; and nothing if neither is whole;
//   - a place saved over it writes one slot, all of it, where the format
//     says (the one that is not the newer whole one, the first where
//     neither is), syncs once, and leaves the other as it was; reading it
//     again gives that place; and with the slot it wrote spoiled, reading
//     gives what it gave before;
//   - the place read, held to a chapter of the blocks given, is in it or
//     at its end: under its own rules its block or the chapter's last, so
//     far into it; found by its source, the block found so far into it,
//     where that began there, and otherwise the start of a block.

#include <zlib.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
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
// The longest file looked at: two slots, and some after them.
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

// What a slot holds, by the format's places.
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

// The slot reading is to take: the whole one with the later number, which
// is less than half the numbers on from the other, counting round past the
// last to 0; the first where neither is later. -1 if neither is whole.
int Newer(const Bytes& bytes) {
  const Slot first = SlotOf(bytes, 0);
  const Slot second = SlotOf(bytes, 1);
  const std::uint64_t on = (std::uint64_t{second.sequence} + 0x100000000ULL - first.sequence) % 0x100000000ULL;
  if (second.whole && (!first.whole || (on != 0 && on < 0x80000000ULL))) {
    return 1;
  }
  return first.whole ? 0 : -1;
}

// Reads the place, holding the reading to what it may ask of storage.
PlaceStatus Read(FakeStorage& storage, PlaceFile& file, SavedPlace& place) {
  const std::size_t size = storage.entries.at(kPath).data.size();
  storage.reads.clear();
  const int writes = storage.writes;
  const PlaceStatus status = file.Read(kPath, place);
  BN_FUZZ_CHECK(status != PlaceStatus::kStoreFailed, "reading failed with storage that does not");
  BN_FUZZ_CHECK(storage.reads.size() == std::min<std::size_t>(size / kSlot, 2), "a read for each slot there is");
  for (const FakeStorage::ReadCall& read : storage.reads) {
    BN_FUZZ_CHECK(read.size == kSlot && read.offset % kSlot == 0, "a read of a slot");
  }
  BN_FUZZ_CHECK(storage.writes == writes, "reading wrote");
  BN_FUZZ_CHECK(storage.OpenCount() == 0, "a file was left open");
  return status;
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
  SavedPlace read;
  const PlaceStatus status = Read(storage, file, read);
  const int newer = Newer(bytes);
  if (newer < 0) {
    BN_FUZZ_CHECK(status == PlaceStatus::kNone, "a place where no slot is whole");
  } else {
    BN_FUZZ_CHECK(status == PlaceStatus::kOk, "no place where a slot is whole");
    BN_FUZZ_CHECK(read == SlotOf(bytes, static_cast<std::size_t>(newer)).place, "not the newer slot's place");
  }

  // Held to a chapter.
  if (status == PlaceStatus::kOk) {
    const PlaceInChapter own = bn::epub::PlaceUnderItsRules(read, blocks);
    if (blocks == 0) {
      BN_FUZZ_CHECK(own == PlaceInChapter{}, "a place in a chapter of no blocks");
    } else {
      BN_FUZZ_CHECK(own.block == std::min(read.block, blocks - 1) && own.into == read.into,
                    "not its block, or the chapter's last");
    }
    if ((choices & 0x04U) != 0) {
      found.source = read.source;
    }
    const PlaceInChapter bySource = bn::epub::PlaceFromSource(read, found, blocks);
    BN_FUZZ_CHECK(bySource.block <= blocks, "past the chapter's end");
    BN_FUZZ_CHECK(bySource.into == 0 || bySource.into == read.into, "so far into a block that is not its own");
    if (found.found && found.block < blocks && found.source == read.source) {
      BN_FUZZ_CHECK(bySource.block == found.block && bySource.into == read.into, "not the block found");
    }
  }

  // Saved over, and read again.
  SavedPlace saved = read;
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
  SavedPlace again;
  BN_FUZZ_CHECK(Read(storage, file, again) == PlaceStatus::kOk && again == saved, "the place saved is not read");

  // The slot written spoiled, as a cut while it was written could leave it.
  Bytes spoilt = after;
  spoilt[slot * kSlot + 40] ^= 0x01U;
  storage.Put(kPath, spoilt);
  SavedPlace before;
  const PlaceStatus spoiltStatus = Read(storage, file, before);
  BN_FUZZ_CHECK(spoiltStatus == status, "a spoiled save changed what is read");
  if (status == PlaceStatus::kOk) {
    BN_FUZZ_CHECK(before == read, "a spoiled save changed the place read");
  }
  return 0;
}
