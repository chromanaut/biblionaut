// The fuzz target for the file that keeps the reader's settings
// (settings/settings_file.h). The target reads a file from the card, saves
// settings over it and reads them again.
//
// The input:
//
//   byte 0   bit 0: the target repairs the first slot's magic, version and
//                   checksum, where the file is long enough to hold the slot
//            bit 1: the same for the second slot
//   the rest    the file's bytes
//
// What must hold, whatever the bytes are:
//
//   - reading ends in settings or a status. It reads storage once for each
//     slot that the file is long enough to hold, one slot at a time, writes
//     nothing, and leaves no file open;
//   - reading returns settings only if a slot is whole, which the target
//     works out from the format's layout (and zlib's CRC-32). They are those
//     of the whole slot with the later number, counting around, or of the
//     first slot where neither is later, as the format reads them: a
//     typeface other than the sans reads as the serif, an alignment other
//     than "as in the book" or "justified" as left, a sleep screen other
//     than the band or the plain page as the cover, a path longer than the
//     most a path holds as no book, a light's byte of 0 or above 101 as no
//     light (any other is the position plus one), a vibration's byte other
//     than 1 (off) or 2 (on) as none, a warmth's byte of 0 or above 101 as
//     no warmth (any other is the warmth plus one), a byte for the light's
//     switch other than 1 (off) or 2 (on) as none, a byte at 330 other than 1
//     as not asleep in the library, and a title at 332 that the byte at 331
//     says is longer than 120 bytes as no title. Reading returns no settings if
//     neither slot is whole;
//   - saving settings over the file writes one whole slot where the format
//     specifies (the one that is not the newer whole one, or the first where
//     neither is), syncs once, and leaves the other slot unchanged. Reading
//     again returns those settings. With the slot it wrote damaged, reading
//     returns what it returned before.

#include <zlib.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <vector>

#include "core/light.h"
#include "core/slot_file.h"
#include "core/storage.h"
#include "draw/font.h"
#include "fuzz_support.h"
#include "layout/reading_choices.h"
#include "settings/reader_settings.h"
#include "settings/settings_file.h"
#include "storage_fakes.h"

namespace {

using bn::core::SlotStatus;
using bn::reader::ReaderSettings;
using bn::reader::SettingsFile;
using bn::test::FakeStorage;
using Bytes = std::vector<std::uint8_t>;

const char* const kPath = "/settings";
constexpr std::size_t kSlot = 512;
// The version of the format, and where a slot holds the light, the
// vibration, the light's warmth, the margin, the light's switch, and whether
// the device went to sleep in the library.
constexpr std::uint8_t kVersion = 2;
constexpr std::size_t kAtLight = 273;
constexpr std::size_t kAtVibration = 274;
constexpr std::size_t kAtWarmth = 275;
constexpr std::size_t kAtMargin = 276;
constexpr std::size_t kAtLightSwitch = 278;
constexpr std::size_t kAtInLibrary = 330;
constexpr std::size_t kAtPart = 331;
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
  ReaderSettings settings;
};

Slot SlotOf(const Bytes& bytes, std::size_t index) {
  Slot slot;
  const std::size_t at = index * kSlot;
  if (bytes.size() < at + kSlot) {
    return slot;
  }
  slot.whole = bytes[at] == 'B' && bytes[at + 1] == 'N' && bytes[at + 2] == 'S' && bytes[at + 3] == 'T' &&
               U16(bytes, at + 4) == kVersion && U32(bytes, at + 508) == Crc(bytes, at, 508);
  slot.sequence = U32(bytes, at + 8);
  const auto pixels = U16(bytes, at + 326);
  const auto density = U16(bytes, at + 328);
  if (pixels != 0 && density != 0) {
    slot.settings.bodySize = {static_cast<std::uint16_t>(pixels), static_cast<std::uint16_t>(density)};
  }
  slot.settings.kind = bytes[at + 13] == 1 ? bn::draw::FaceRole::kSans : bn::draw::FaceRole::kSerif;
  if (bytes[at + 13] <= 1 && bytes[at + 279] <= 46) {
    const auto start = bytes.begin() + static_cast<std::ptrdiff_t>(at + 280);
    (void)slot.settings.SetFamily(std::string(start, start + bytes[at + 279]));
  }
  switch (bytes[at + 14]) {
    case 1:
      slot.settings.justification = bn::layout::Justification::kAsTheBook;
      break;
    case 2:
      slot.settings.justification = bn::layout::Justification::kJustified;
      break;
    default:
      slot.settings.justification = bn::layout::Justification::kRagged;
      break;
  }
  switch (bytes[at + 15]) {
    case 1:
      slot.settings.sleepScreen = bn::reader::SleepScreen::kBand;
      break;
    case 2:
      slot.settings.sleepScreen = bn::reader::SleepScreen::kPlain;
      break;
    default:
      slot.settings.sleepScreen = bn::reader::SleepScreen::kCover;
      break;
  }
  const std::uint32_t length = U16(bytes, at + 16);
  if (length <= ReaderSettings::kMostPathBytes) {
    const std::string path(bytes.begin() + static_cast<std::ptrdiff_t>(at + 18),
                           bytes.begin() + static_cast<std::ptrdiff_t>(at + 18 + length));
    (void)slot.settings.SetBook(path);
  }
  const std::uint8_t light = bytes[at + kAtLight];
  if (light >= 1 && light <= bn::core::kLightMost + 1) {
    slot.settings.light = static_cast<std::uint8_t>(light - 1);
  }
  const std::uint8_t vibration = bytes[at + kAtVibration];
  if (vibration == 1 || vibration == 2) {
    slot.settings.vibration = vibration == 2;
  }
  const std::uint32_t margin = U16(bytes, at + kAtMargin);
  if (margin >= 1 && margin <= ReaderSettings::kMostMargin + 1) {
    slot.settings.margin = static_cast<std::uint16_t>(margin - 1);
  }
  const std::uint8_t warmth = bytes[at + kAtWarmth];
  if (warmth >= 1 && warmth <= bn::core::kWarmthMost + 1) {
    slot.settings.warmth = static_cast<std::uint8_t>(warmth - 1);
  }
  const std::uint8_t lightSwitch = bytes[at + kAtLightSwitch];
  if (lightSwitch == 1 || lightSwitch == 2) {
    slot.settings.lightOn = lightSwitch == 2;
  }
  slot.settings.inLibrary = bytes[at + kAtInLibrary] == 1;
  const std::uint8_t part = bytes[at + kAtPart];
  if (part <= ReaderSettings::kMostPartBytes) {
    const auto start = bytes.begin() + static_cast<std::ptrdiff_t>(at + kAtPart + 1);
    slot.settings.SetPart(std::string(start, start + part));
  }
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

// Reads the settings, and checks that reading requests from storage only
// what it may.
std::expected<ReaderSettings, SlotStatus> Read(FakeStorage& storage, SettingsFile& file) {
  const std::size_t size = storage.entries.at(kPath).data.size();
  storage.reads.clear();
  const int writes = storage.writes;
  const std::expected<ReaderSettings, SlotStatus> read = file.Read(kPath);
  BN_FUZZ_CHECK(read.has_value() || read.error() != SlotStatus::kStoreFailed,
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
  const std::span<const std::uint8_t> rest = input.Rest();
  Bytes bytes(rest.begin(), rest.begin() + static_cast<std::ptrdiff_t>(std::min(rest.size(), kMostBytes)));
  for (std::size_t index = 0; index < 2; ++index) {
    const std::size_t at = index * kSlot;
    if ((choices & (1U << index)) != 0 && bytes.size() >= at + kSlot) {
      bytes[at] = 'B';
      bytes[at + 1] = 'N';
      bytes[at + 2] = 'S';
      bytes[at + 3] = 'T';
      bytes[at + 4] = kVersion;
      bytes[at + 5] = 0;
      Put32(bytes, at + 508, Crc(bytes, at, 508));
    }
  }

  FakeStorage storage;
  BN_FUZZ_CHECK(storage.Start() == bn::core::StorageStatus::kOk, "the storage would not start");
  storage.Put(kPath, bytes);
  SettingsFile file(storage);

  // Read.
  const std::expected<ReaderSettings, SlotStatus> read = Read(storage, file);
  const int newer = Newer(bytes);
  if (newer < 0) {
    BN_FUZZ_CHECK(read == std::unexpected(SlotStatus::kNone), "settings where no slot is whole");
  } else {
    BN_FUZZ_CHECK(read.has_value(), "no settings where a slot is whole");
    BN_FUZZ_CHECK(*read == SlotOf(bytes, static_cast<std::size_t>(newer)).settings, "not the newer slot's settings");
  }

  // Saves other settings over the file, and reads them again.
  ReaderSettings saved = read.value_or(ReaderSettings{});
  saved.bodySize = {static_cast<std::uint16_t>(saved.bodySize.pixels % 38 + 1), 217};
  saved.margin = static_cast<std::uint16_t>((saved.margin.value_or(0) + 1) % (ReaderSettings::kMostMargin + 1));
  saved.kind = saved.kind == bn::draw::FaceRole::kSans ? bn::draw::FaceRole::kSerif : bn::draw::FaceRole::kSans;
  saved.sleepScreen = saved.sleepScreen == bn::reader::SleepScreen::kPlain ? bn::reader::SleepScreen::kCover
                                                                           : bn::reader::SleepScreen::kPlain;
  // No light becomes 0, and a position one more, up to the most and then
  // none again.
  if (!saved.light) {
    saved.light = 0;
  } else if (*saved.light < bn::core::kLightMost) {
    saved.light = static_cast<std::uint8_t>(*saved.light + 1);
  } else {
    saved.light.reset();
  }
  // No vibration becomes off, off becomes on, and on becomes none.
  if (!saved.vibration) {
    saved.vibration = false;
  } else if (!*saved.vibration) {
    saved.vibration = true;
  } else {
    saved.vibration.reset();
  }
  // No warmth becomes 0, and a warmth one more, up to the most and then none
  // again.
  if (!saved.warmth) {
    saved.warmth = 0;
  } else if (*saved.warmth < bn::core::kWarmthMost) {
    saved.warmth = static_cast<std::uint8_t>(*saved.warmth + 1);
  } else {
    saved.warmth.reset();
  }
  // No switch becomes off, off becomes on, and on becomes none.
  if (!saved.lightOn) {
    saved.lightOn = false;
  } else if (!*saved.lightOn) {
    saved.lightOn = true;
  } else {
    saved.lightOn.reset();
  }
  saved.inLibrary = !saved.inLibrary;
  // The title one byte longer, up to the most and then none again.
  const std::string title(saved.Part());
  saved.SetPart(title.size() < ReaderSettings::kMostPartBytes ? title + 'n' : std::string());
  storage.written.clear();
  const int syncs = storage.syncs;
  BN_FUZZ_CHECK(file.Write(kPath, saved) == SlotStatus::kOk, "saving failed with storage that does not");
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
  BN_FUZZ_CHECK(written.whole && written.settings == saved, "the slot written is not the settings");
  BN_FUZZ_CHECK(Read(storage, file) == saved, "the settings saved are not read");

  // Damages the slot written, as a power loss during the write could.
  Bytes spoilt = after;
  spoilt[slot * kSlot + 12] ^= 0x01U;
  storage.Put(kPath, spoilt);
  BN_FUZZ_CHECK(Read(storage, file) == read, "a spoiled save changed what is read");
  return 0;
}
