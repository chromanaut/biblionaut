#include "settings/reader_settings.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "core/text.h"
#include "core/utf8.h"
#include "draw/font.h"

namespace bn::reader {

const char* FaceKindName(draw::FaceRole kind) noexcept { return kind == draw::FaceRole::kSans ? "sans" : "serif"; }

const char* SleepScreenName(SleepScreen screen) noexcept {
  switch (screen) {
    case SleepScreen::kCover:
      return "the cover";
    case SleepScreen::kBand:
      return "a band over the page";
    case SleepScreen::kPlain:
      return "a plain page";
  }
  return "?";
}

std::uint16_t BodySize::AtDensity(std::uint16_t density) const noexcept {
  if (!Valid() || density == 0) {
    return 0;
  }
  const auto rounded = (std::uint32_t{pixels} * density + pixelsPerInch / 2U) / pixelsPerInch;
  return static_cast<std::uint16_t>(std::clamp<std::uint32_t>(rounded, 1, UINT16_MAX));
}

bool ReaderSettings::SetFamily(std::string_view name) noexcept {
  familyLength = 0;
  if (!name.empty() && !draw::ValidFamilyName(name)) {
    return false;
  }
  std::ranges::copy(name, familyBytes.begin());
  familyLength = static_cast<std::uint8_t>(name.size());
  return true;
}

bool ReaderSettings::SetBook(std::string_view path) noexcept {
  if (path.size() > kMostPathBytes) {
    bookLength = 0;
    return false;
  }
  std::ranges::copy(path, bookBytes.begin());
  std::fill(bookBytes.begin() + static_cast<std::ptrdiff_t>(path.size()), bookBytes.end(), '\0');
  bookLength = static_cast<std::uint16_t>(path.size());
  return true;
}

void ReaderSettings::SetPart(std::string_view title) noexcept {
  const std::string_view kept = core::Part(title, 0, core::WholeCharacterBytes(title, kMostPartBytes));
  std::ranges::copy(kept, partBytes.begin());
  partLength = static_cast<std::uint8_t>(kept.size());
}

bool ReaderSettings::operator==(const ReaderSettings& other) const noexcept {
  return bodySize == other.bodySize && kind == other.kind && Family() == other.Family() &&
         justification == other.justification && sleepScreen == other.sleepScreen && Book() == other.Book() &&
         inLibrary == other.inLibrary && Part() == other.Part() && libraryPlace == other.libraryPlace &&
         light == other.light && lightOn == other.lightOn && vibration == other.vibration && warmth == other.warmth &&
         margin == other.margin;
}

}  // namespace bn::reader
