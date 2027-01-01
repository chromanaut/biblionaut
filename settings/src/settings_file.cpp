#include "settings/settings_file.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <string_view>

#include "books/library_place.h"
#include "core/endian.h"
#include "core/light.h"
#include "core/slot_file.h"
#include "core/text.h"
#include "draw/font.h"
#include "layout/reading_choices.h"
#include "settings/reader_settings.h"

namespace bn::reader {

namespace {

// docs/settings.md, The file, has the layout.
constexpr std::size_t kAtKind = 13;
constexpr std::size_t kAtJustification = 14;
constexpr std::size_t kAtSleepScreen = 15;
constexpr std::size_t kAtBookLength = 16;
constexpr std::size_t kAtBook = 18;
constexpr std::size_t kAtLight = kAtBook + ReaderSettings::kMostPathBytes;
constexpr std::size_t kAtVibration = kAtLight + 1;
constexpr std::size_t kAtWarmth = kAtVibration + 1;
constexpr std::size_t kAtMargin = kAtWarmth + 1;
constexpr std::size_t kAtLightSwitch = kAtMargin + 2;
constexpr std::size_t kAtFamilyLength = kAtLightSwitch + 1;
constexpr std::size_t kAtFamily = kAtFamilyLength + 1;
constexpr std::size_t kAtPixels = kAtFamily + draw::kMostFamilyBytes;
constexpr std::size_t kAtDensity = kAtPixels + 2;
constexpr std::size_t kAtInLibrary = kAtDensity + 2;
constexpr std::size_t kAtPartLength = kAtInLibrary + 1;
constexpr std::size_t kAtPart = kAtPartLength + 1;
constexpr std::size_t kAtPlaceRead = kAtPart + ReaderSettings::kMostPartBytes;
constexpr std::size_t kAtPlaceChecksum = kAtPlaceRead + 4;
constexpr std::size_t kAtPlaceRow = kAtPlaceChecksum + 4;
constexpr std::size_t kAtPlaceLength = kAtPlaceRow + 1;
constexpr std::size_t kAtPlaceName = kAtPlaceLength + 1;
static_assert(kAtPlaceName + LibraryPlace::kMostNameBytes <= core::kSlotAtChecksum);

constexpr std::uint8_t kSerif = 0;
constexpr std::uint8_t kSans = 1;
constexpr std::uint8_t kRagged = 0;
constexpr std::uint8_t kAsTheBook = 1;
constexpr std::uint8_t kJustified = 2;
constexpr std::uint8_t kCover = 0;
constexpr std::uint8_t kBand = 1;
constexpr std::uint8_t kPlain = 2;
constexpr std::uint8_t kNoLight = 0;
constexpr std::uint8_t kNoVibration = 0;
constexpr std::uint8_t kNoWarmth = 0;
constexpr std::uint8_t kVibrationOff = 1;
constexpr std::uint8_t kVibrationOn = 2;
constexpr std::uint8_t kNoLightSwitch = 0;
constexpr std::uint8_t kLightSwitchedOff = 1;
constexpr std::uint8_t kLightSwitchedOn = 2;

std::uint8_t KindByte(draw::FaceRole kind) noexcept { return kind == draw::FaceRole::kSans ? kSans : kSerif; }

draw::FaceRole KindOf(std::uint8_t byte) noexcept {
  return byte == kSans ? draw::FaceRole::kSans : draw::FaceRole::kSerif;
}

std::uint8_t JustificationByte(layout::Justification justification) noexcept {
  switch (justification) {
    case layout::Justification::kRagged:
      return kRagged;
    case layout::Justification::kAsTheBook:
      return kAsTheBook;
    case layout::Justification::kJustified:
      return kJustified;
  }
  return kRagged;
}

layout::Justification JustificationOf(std::uint8_t byte) noexcept {
  switch (byte) {
    case kAsTheBook:
      return layout::Justification::kAsTheBook;
    case kJustified:
      return layout::Justification::kJustified;
    default:
      return layout::Justification::kRagged;
  }
}

std::uint8_t SleepScreenByte(SleepScreen screen) noexcept {
  switch (screen) {
    case SleepScreen::kCover:
      return kCover;
    case SleepScreen::kBand:
      return kBand;
    case SleepScreen::kPlain:
      return kPlain;
  }
  return kCover;
}

SleepScreen SleepScreenOf(std::uint8_t byte) noexcept {
  switch (byte) {
    case kBand:
      return SleepScreen::kBand;
    case kPlain:
      return SleepScreen::kPlain;
    default:
      return SleepScreen::kCover;
  }
}

}  // namespace

void StoreSettingsSlot(const ReaderSettings& settings, std::uint32_t sequence, core::Slot out) noexcept {
  std::ranges::fill(out, std::uint8_t{0});
  out[kAtKind] = KindByte(settings.kind);
  out[kAtJustification] = JustificationByte(settings.justification);
  out[kAtSleepScreen] = SleepScreenByte(settings.sleepScreen);
  const std::string_view book = settings.Book();
  core::StoreLe16(out.subspan<kAtBookLength, 2>(), static_cast<std::uint16_t>(book.size()));
  std::ranges::transform(book, out.begin() + kAtBook, [](char c) { return static_cast<std::uint8_t>(c); });
  // Zero means no value, so the position is stored plus one.
  out[kAtLight] =
      settings.light ? static_cast<std::uint8_t>(std::min(*settings.light, core::kLightMost) + 1) : kNoLight;
  out[kAtVibration] = !settings.vibration ? kNoVibration : *settings.vibration ? kVibrationOn : kVibrationOff;
  out[kAtWarmth] =
      settings.warmth ? static_cast<std::uint8_t>(std::min(*settings.warmth, core::kWarmthMost) + 1) : kNoWarmth;
  if (settings.margin) {
    core::StoreLe16(out.subspan<kAtMargin, 2>(),
                    static_cast<std::uint16_t>(std::min(*settings.margin, ReaderSettings::kMostMargin) + 1));
  }
  out[kAtLightSwitch] = !settings.lightOn ? kNoLightSwitch : *settings.lightOn ? kLightSwitchedOn : kLightSwitchedOff;
  const auto family = core::BytesOf(settings.Family());
  out[kAtFamilyLength] = static_cast<std::uint8_t>(family.size());
  std::ranges::copy(family, out.begin() + kAtFamily);
  if (settings.bodySize.Valid()) {
    core::StoreLe16(out.subspan<kAtPixels, 2>(), settings.bodySize.pixels);
    core::StoreLe16(out.subspan<kAtDensity, 2>(), settings.bodySize.pixelsPerInch);
  }
  out[kAtInLibrary] = settings.inLibrary ? 1 : 0;
  const auto part = core::BytesOf(settings.Part());
  out[kAtPartLength] = static_cast<std::uint8_t>(part.size());
  std::ranges::copy(part, out.begin() + kAtPart);
  const LibraryPlace& place = settings.libraryPlace;
  core::StoreLe32(out.subspan<kAtPlaceRead, 4>(), place.read);
  core::StoreLe32(out.subspan<kAtPlaceChecksum, 4>(), place.nameChecksum);
  out[kAtPlaceRow] = place.row;
  out[kAtPlaceLength] = place.nameLength;
  std::ranges::copy(core::BytesOf(place.Name()), out.begin() + kAtPlaceName);
  core::SealSlot(kSettingsKind, sequence, out);
}

bool LoadSettingsSlot(core::ConstSlot in, ReaderSettings& settings, std::uint32_t& sequence) noexcept {
  if (!core::SlotIsWhole(kSettingsKind, in, sequence)) {
    return false;
  }
  settings = {};
  const BodySize size{core::LoadLe16(in.subspan<kAtPixels, 2>()), core::LoadLe16(in.subspan<kAtDensity, 2>())};
  if (size.Valid()) {
    settings.bodySize = size;
  }
  settings.kind = KindOf(in[kAtKind]);
  if (in[kAtFamilyLength] <= draw::kMostFamilyBytes && in[kAtKind] <= kSans) {
    (void)settings.SetFamily(core::TextOf(in.subspan(kAtFamily, in[kAtFamilyLength])));
  }
  settings.justification = JustificationOf(in[kAtJustification]);
  settings.sleepScreen = SleepScreenOf(in[kAtSleepScreen]);
  const std::uint16_t length = core::LoadLe16(in.subspan<kAtBookLength, 2>());
  if (length <= ReaderSettings::kMostPathBytes) {
    const auto book = in.subspan(kAtBook, length);
    std::ranges::transform(book, settings.bookBytes.begin(), [](std::uint8_t byte) { return static_cast<char>(byte); });
    settings.bookLength = length;
  }
  if (in[kAtLight] != kNoLight && in[kAtLight] <= core::kLightMost + 1) {
    settings.light = static_cast<std::uint8_t>(in[kAtLight] - 1);
  }
  if (in[kAtVibration] == kVibrationOff || in[kAtVibration] == kVibrationOn) {
    settings.vibration = in[kAtVibration] == kVibrationOn;
  }
  if (in[kAtWarmth] != kNoWarmth && in[kAtWarmth] <= core::kWarmthMost + 1) {
    settings.warmth = static_cast<std::uint8_t>(in[kAtWarmth] - 1);
  }
  const std::uint16_t margin = core::LoadLe16(in.subspan<kAtMargin, 2>());
  if (margin != 0 && margin <= ReaderSettings::kMostMargin + 1) {
    settings.margin = static_cast<std::uint16_t>(margin - 1);
  }
  if (in[kAtLightSwitch] == kLightSwitchedOff || in[kAtLightSwitch] == kLightSwitchedOn) {
    settings.lightOn = in[kAtLightSwitch] == kLightSwitchedOn;
  }
  settings.inLibrary = in[kAtInLibrary] == 1;
  if (in[kAtPartLength] <= ReaderSettings::kMostPartBytes) {
    settings.SetPart(core::TextOf(in.subspan(kAtPart, in[kAtPartLength])));
  }
  if (in[kAtPlaceLength] <= LibraryPlace::kMostNameBytes) {
    LibraryPlace& place = settings.libraryPlace;
    place.SetName(core::TextOf(in.subspan(kAtPlaceName, in[kAtPlaceLength])));
    place.nameChecksum = core::LoadLe32(in.subspan<kAtPlaceChecksum, 4>());
    place.read = core::LoadLe32(in.subspan<kAtPlaceRead, 4>());
    place.row = in[kAtPlaceRow];
  }
  return true;
}

std::expected<ReaderSettings, core::SlotStatus> SettingsFile::Read(std::string_view path) noexcept {
  const core::SlotStatus read = file_.Read(path, slot_);
  if (read != core::SlotStatus::kOk) {
    return std::unexpected(read);
  }
  ReaderSettings settings;
  std::uint32_t sequence = 0;
  // This cannot fail, because SlotFile returns only a whole slot.
  if (!LoadSettingsSlot(slot_, settings, sequence)) {
    return std::unexpected(core::SlotStatus::kNone);
  }
  return settings;
}

core::SlotStatus SettingsFile::Write(std::string_view path, const ReaderSettings& settings) noexcept {
  // SlotFile replaces the sequence number.
  StoreSettingsSlot(settings, 0, slot_);
  return file_.Write(path, slot_);
}

}  // namespace bn::reader
