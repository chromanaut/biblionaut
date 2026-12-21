#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <string_view>

#include "core/slot_file.h"
#include "core/storage.h"
#include "draw/font.h"
#include "layout/reading_choices.h"

// The reader's settings, which the book viewer keeps on the card
// (kSettingsPath, reader/card_paths.h), so that it starts as it was left:
// in the book it had open, in the same size, typeface and alignment. They
// also keep what the screen shows while the device sleeps, the front
// light's position on a device with a light (core/light.h), whether the
// reader switched that light off, and its warmth on a device whose light has
// two colors, and whether a touch buzzes the vibration motor on a device
// with one (core/haptics.h).
//
// The size is kept as its position in the fonts image's list of sizes, not
// in pixels: an image made for a denser panel scales the same list of
// sizes, so the same position is about the same size on the page, and a
// card moved between two devices keeps it.
//
// The file is a slot file (core/slot_file.h): two slots of 512 bytes,
// written in turn, so that a power loss while the settings are being saved
// loses that change and no other. A slot holds:
//
//   0     4  "BNST"
//   4     2  the version of the format
//   6     2  zeros
//   8     4  a sequence number, one more with every save
//   12    1  the size's position in the fonts image's list of sizes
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
//   279      zeros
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
// switch. The code that uses the size's position must clamp it to the sizes
// that the fonts image has.
//
// Version 2 has fields for vibration, warmth, margin and the light's switch,
// or zeros in their place: a firmware that does not know a byte writes a zero there, which
// reads as none kept, and ignores the byte where another firmware wrote it.

namespace bn::reader {

// The version of the format this reads and writes.
inline constexpr std::uint16_t kSettingsFormat = 2;
// What marks a slot of the settings file.
inline constexpr core::SlotKind kSettingsKind = {.magic = {'B', 'N', 'S', 'T'}, .version = kSettingsFormat};

// What the screen shows while the device sleeps, under a line that says
// how to wake it.
enum class SleepScreen : std::uint8_t {
  kCover = 0,  // The book's cover; for a book with no cover, the plain page.
  kBand,       // The page shown, with a band across its foot.
  kPlain,      // A page with the book's title and the chapter.
};

// "the cover", "a band over the page" or "a plain page".
const char* SleepScreenName(SleepScreen screen) noexcept;

// The settings.
struct ReaderSettings {
  // The most bytes of the open book's path: the most a path on the card
  // holds.
  static constexpr std::size_t kMostPathBytes = 255;

  // The size's position in the fonts image's list of sizes, 0 for the
  // first.
  std::uint8_t sizeStep = 0;
  draw::FaceRole kind = draw::FaceRole::kSerif;
  layout::Justification justification = layout::Justification::kRagged;
  SleepScreen sleepScreen = SleepScreen::kCover;
  // The open book's path on the card, such as "/books/Dune.epub"; empty
  // for none.
  std::array<char, kMostPathBytes> bookBytes{};
  std::uint16_t bookLength = 0;
  // The front light's position, 0 to core::kLightMost; none until the
  // reader sets the light, so that the light starts as the device starts
  // it.
  std::optional<std::uint8_t> light;
  // Whether the light is switched on. Off keeps the position, which the
  // light returns to when the reader switches it on again. None until the
  // reader switches the light: it then starts on at a position above 0.
  std::optional<bool> lightOn;
  // Whether a touch buzzes the vibration motor; none until the reader
  // chooses, so that the motor buzzes as the device starts it.
  std::optional<bool> vibration;
  // The front light's warmth, 0 to core::kWarmthMost; none until the reader
  // sets it, so that the light starts at the warmth the device gives it.
  std::optional<std::uint8_t> warmth;
  // No display can use more than a quarter of its narrower side.
  static constexpr std::uint16_t kMostMargin = UINT16_MAX / 4;
  std::optional<std::uint16_t> margin = std::nullopt;

  std::string_view Book() const noexcept { return {bookBytes.data(), bookLength}; }
  // Keeps `path` as the open book's. Returns false, and keeps no book, if
  // the path is longer than kMostPathBytes.
  bool SetBook(std::string_view path) noexcept;

  bool operator==(const ReaderSettings& other) const noexcept;
};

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
