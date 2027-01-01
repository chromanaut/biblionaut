// The fuzz target for the file that stores the reader's settings
// (settings/settings_file.h). The target reads a file from the card, saves
// other settings over it, and reads them again.
//
// A slot is whole if the file holds all of it, and its magic, version, and
// checksum are valid.
//
// The input:
//
//   byte 0    bit 0: the target repairs the first slot's magic, version, and
//             checksum, if the file is long enough to hold the slot
//             bit 1: the same for the second slot
//   the rest  the file's bytes
//
// The target decodes the slots itself (SlotOf()), and checks that:
//
//   - Read() reads storage once for each slot that the file is long enough to
//     hold, one slot at a time. It writes nothing, and leaves no file open;
//   - Read() returns the settings of the newer whole slot, as Newer() finds it,
//     and kNone if neither slot is whole;
//   - Read() accepts any value in a whole slot. It replaces an unknown typeface
//     with the serif, an unknown alignment with ragged, and an unknown sleep
//     screen with the cover. It leaves unset a light, a warmth, a margin, a
//     vibration, or a light switch that is out of range, and a path, a title,
//     or a library page whose book's name is too long;
//   - Write() writes one whole slot and syncs once. It overwrites the slot that
//     is not the newer whole one, or the first slot if neither is whole. It
//     leaves the other slot unchanged. Read() then returns the saved settings;
//   - if the target then damages the slot that Write() wrote, Read() returns
//     what it returned before the save.

#include <zlib.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <vector>

#include "books/library_place.h"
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
// The version of the format, and the offsets in a slot of the light, the
// vibration, the light's warmth, the margin, the light's switch, whether the
// device went to sleep in the library, the title of the book's part, and the
// library's page.
constexpr std::uint8_t kVersion = 2;
constexpr std::size_t kAtLight = 273;
constexpr std::size_t kAtVibration = 274;
constexpr std::size_t kAtWarmth = 275;
constexpr std::size_t kAtMargin = 276;
constexpr std::size_t kAtLightSwitch = 278;
constexpr std::size_t kAtInLibrary = 330;
constexpr std::size_t kAtPart = 331;
constexpr std::size_t kAtPlace = 452;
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

// The contents of a slot, read at the offsets that the format specifies.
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
  const std::uint8_t name = bytes[at + kAtPlace + 9];
  if (name <= bn::reader::LibraryPlace::kMostNameBytes) {
    bn::reader::LibraryPlace& place = slot.settings.libraryPlace;
    const auto start = bytes.begin() + static_cast<std::ptrdiff_t>(at + kAtPlace + 10);
    place.SetName(std::string(start, start + name));
    place.read = U32(bytes, at + kAtPlace);
    place.nameChecksum = U32(bytes, at + kAtPlace + 4);
    place.row = bytes[at + kAtPlace + 8];
  }
  return slot;
}

// Returns the slot that Read() must use: the whole slot with the later number.
// The numbers wrap around, so a number is later if it is ahead of the other by
// less than half the range. Returns the first slot if neither number is later,
// and -1 if neither slot is whole.
int Newer(const Bytes& bytes) {
  const Slot first = SlotOf(bytes, 0);
  const Slot second = SlotOf(bytes, 1);
  const std::uint64_t on = (std::uint64_t{second.sequence} + 0x100000000ULL - first.sequence) % 0x100000000ULL;
  if (second.whole && (!first.whole || (on != 0 && on < 0x80000000ULL))) {
    return 1;
  }
  return first.whole ? 0 : -1;
}

// Reads the settings, and checks how the reading used storage.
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

  const std::expected<ReaderSettings, SlotStatus> read = Read(storage, file);
  const int newer = Newer(bytes);
  if (newer < 0) {
    BN_FUZZ_CHECK(read == std::unexpected(SlotStatus::kNone), "settings where no slot is whole");
  } else {
    BN_FUZZ_CHECK(read.has_value(), "no settings where a slot is whole");
    BN_FUZZ_CHECK(*read == SlotOf(bytes, static_cast<std::size_t>(newer)).settings, "not the newer slot's settings");
  }

  // Save other settings over the file, and read them again.
  ReaderSettings saved = read.value_or(ReaderSettings{});
  saved.bodySize = {static_cast<std::uint16_t>(saved.bodySize.pixels % 38 + 1), 217};
  saved.margin = static_cast<std::uint16_t>((saved.margin.value_or(0) + 1) % (ReaderSettings::kMostMargin + 1));
  saved.kind = saved.kind == bn::draw::FaceRole::kSans ? bn::draw::FaceRole::kSerif : bn::draw::FaceRole::kSans;
  saved.sleepScreen = saved.sleepScreen == bn::reader::SleepScreen::kPlain ? bn::reader::SleepScreen::kCover
                                                                           : bn::reader::SleepScreen::kPlain;
  // Each optional setting changes to its next value. The value after the
  // highest is unset, and the value after unset is the lowest.
  if (!saved.light) {
    saved.light = 0;
  } else if (*saved.light < bn::core::kLightMost) {
    saved.light = static_cast<std::uint8_t>(*saved.light + 1);
  } else {
    saved.light.reset();
  }
  if (!saved.vibration) {
    saved.vibration = false;
  } else if (!*saved.vibration) {
    saved.vibration = true;
  } else {
    saved.vibration.reset();
  }
  if (!saved.warmth) {
    saved.warmth = 0;
  } else if (*saved.warmth < bn::core::kWarmthMost) {
    saved.warmth = static_cast<std::uint8_t>(*saved.warmth + 1);
  } else {
    saved.warmth.reset();
  }
  if (!saved.lightOn) {
    saved.lightOn = false;
  } else if (!*saved.lightOn) {
    saved.lightOn = true;
  } else {
    saved.lightOn.reset();
  }
  saved.inLibrary = !saved.inLibrary;
  // The title grows by one byte, and the longest title becomes empty.
  const std::string title(saved.Part());
  saved.SetPart(title.size() < ReaderSettings::kMostPartBytes ? title + 'n' : std::string());
  // The name of the first book of the library's page changes in the same way.
  const std::string name(saved.libraryPlace.Name());
  saved.libraryPlace.SetName(name.size() < bn::reader::LibraryPlace::kMostNameBytes ? name + 'n' : std::string());
  saved.libraryPlace.row ^= 1U;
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

  // Damage the slot that was written, as a power loss during the write could.
  Bytes spoilt = after;
  spoilt[slot * kSlot + 12] ^= 0x01U;
  storage.Put(kPath, spoilt);
  BN_FUZZ_CHECK(Read(storage, file) == read, "a spoiled save changed what is read");
  return 0;
}
