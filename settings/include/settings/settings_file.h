#pragma once

#include <array>
#include <cstdint>
#include <expected>
#include <string_view>

#include "core/slot_file.h"
#include "core/storage.h"
#include "settings/reader_settings.h"

// The reader's settings on the card (kSettingsPath, books/card_paths.h).
// The file is a slot file (core/slot_file.h): two slots of 512 bytes,
// written in turn, so that a power loss while the settings are being saved
// loses that change and no other. A slot holds:
//
//   0     4  "BNST"
//   4     2  the version of the format
//   6     2  zeros
//   8     4  a sequence number, one more with every save
//   12    1  reserved
//   13    1  the typeface: 0 the serif, 1 the sans
//   14    1  the alignment: 0 left, 1 as in the book, 2 justified
//   15    1  the sleep screen: 0 the book's cover, 1 a band over the page,
//            2 a plain page
//   16    2  how many bytes the open book's path has, 0 for none
//   18  255  the open book's path, without a terminator, then zeros
//   273   1  the light's position (core/light.h) plus one, 1 to 101; 0
//            for none kept
//   274   1  the vibration: 1 off, 2 on; 0 for none kept
//   275   1  the light's warmth (core/light.h) plus one, 1 to 101; 0 for
//            none kept
//   276   2  the margin in pixels plus one, 0 for none kept
//   278   1  the light's switch: 1 off, 2 on; 0 for none kept
//   279   1  length of the family name, zero for the role's default
//   280  46  UTF-8 family name, then zeros
//   326   2  preferred pixels per em
//   328   2  pixels per inch on the panel where the size was chosen
//   330   1  1 if the device went to sleep in the library, 0 if not
//   331   1  how many bytes the title at 332 has, 0 for none
//   332 120  the title of the part of the open book that the reader was in as
//            the device went to sleep in the library, in UTF-8, then zeros
//   452      zeros
//   508   4  a CRC-32 of the 508 bytes before (core/checksum.h)
//
// Numbers are little-endian. Whatever bytes a file holds, reading it ends
// in a status, and settings that it returns hold a typeface, an alignment
// and a sleep screen that the viewer knows, and a path of at most
// kMostPathBytes: a slot that names another typeface, alignment or sleep
// screen reads as the serif, as left or as the cover, one with a longer
// path reads as having no book, one whose light's byte or warmth's byte is
// above 101 reads as keeping no light or no warmth, and one whose vibration's
// byte or switch's byte is above 2 reads as keeping no vibration or no
// switch. One whose byte at 330 is above 1 reads as not asleep in the library,
// and one whose byte at 331 is above 120 reads as having no title there.
// Either size value zero means no preference.
//
// Version 2 has fields for vibration, warmth, margin, the light's switch, a family name,
// and the sleep in the library, or zeros in their place: a firmware that does not know a
// byte writes a zero there, which reads as none kept, and ignores the byte where another
// firmware wrote it.

namespace bn::reader {

// The version of the format this reads and writes.
inline constexpr std::uint16_t kSettingsFormat = 2;
// What marks a slot of the settings file.
inline constexpr core::SlotKind kSettingsKind = {.magic = {'B', 'N', 'S', 'T'}, .version = kSettingsFormat};

// Converts settings to a slot as the file holds it, and back.
// LoadSettingsSlot() returns false if the slot is not whole: its four
// bytes, its version or its checksum is wrong.
void StoreSettingsSlot(const ReaderSettings& settings, std::uint32_t sequence, core::Slot out) noexcept;
[[nodiscard]] bool LoadSettingsSlot(core::ConstSlot in, ReaderSettings& settings, std::uint32_t& sequence) noexcept;

// The settings file.
//
// Each call does all its work at once, with few operations on storage, as
// core::SlotFile does. Its memory is inside the object: the slot of the
// settings it reads or saves, and the slot file's.
//
// Used by one task at a time.
class SettingsFile {
 public:
  explicit SettingsFile(core::Storage& storage) noexcept : file_(storage, kSettingsKind) {}

  SettingsFile(const SettingsFile&) = delete;
  SettingsFile& operator=(const SettingsFile&) = delete;
  ~SettingsFile() = default;

  // The settings saved at `path`, from the newer of its whole slots; or
  // why there are none, kNone or kStoreFailed.
  [[nodiscard]] std::expected<ReaderSettings, core::SlotStatus> Read(std::string_view path) noexcept;
  // Saves `settings` at `path`, which need not exist yet, though its
  // directory must. Returns kOk once the settings are safely on the card.
  [[nodiscard]] core::SlotStatus Write(std::string_view path, const ReaderSettings& settings) noexcept;

  // How storage failed, after kStoreFailed.
  core::StorageStatus StoreStatus() const noexcept { return file_.StoreStatus(); }

 private:
  std::array<std::uint8_t, core::kSlotBytes> slot_{};
  core::SlotFile file_;
};

}  // namespace bn::reader
