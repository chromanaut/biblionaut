#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

#include "books/library_place.h"
#include "draw/font.h"
#include "layout/reading_choices.h"

namespace bn::reader {

// Returns "serif" or "sans", for the log. The menu has its own labels.
const char* FaceKindName(draw::FaceRole kind) noexcept;

// The screen that the device shows while it sleeps.
enum class SleepScreen : std::uint8_t {
  kCover = 0,  // The book's cover, or the plain page if the book has none.
  kBand,       // The page shown, with a band across the bottom.
  kPlain,      // A page with the titles of the book and the chapter.
};

// Returns "the cover", "a band over the page", or "a plain page", for the log.
const char* SleepScreenName(SleepScreen screen) noexcept;

// The physical size of an em: the size that the reader chose, and the density
// of the panel at that time. Another panel rounds or limits the size, so save
// this pair and not the result.
struct BodySize {
  std::uint16_t pixels = 0;
  std::uint16_t pixelsPerInch = 0;

  bool Valid() const noexcept { return pixels != 0 && pixelsPerInch != 0; }
  // Returns the same physical size in pixels on a panel of `density`, rounded
  // to the nearest pixel. Returns 0 if this size or `density` is not valid.
  std::uint16_t AtDensity(std::uint16_t density) const noexcept;
  bool operator==(const BodySize&) const noexcept = default;
};

// Everything that the settings file contains (docs/settings.md). A setting
// without a value is one that the reader has not chosen: the device then uses
// its own default.
struct ReaderSettings {
  // The longest path of a book, which is the longest that the card's file
  // system accepts.
  static constexpr std::size_t kMostPathBytes = 255;

  BodySize bodySize;  // Not Valid() until the reader chooses a size.
  draw::FaceRole kind = draw::FaceRole::kSerif;
  layout::Justification justification = layout::Justification::kRagged;
  SleepScreen sleepScreen = SleepScreen::kCover;
  // The open book's path on the card, such as "/books/Dune.epub", or empty.
  std::array<char, kMostPathBytes> bookBytes{};
  std::uint16_t bookLength = 0;
  // Whether the device went to sleep in the library, or in Settings or Stats
  // beside it. The next start then shows the library.
  bool inLibrary = false;
  // The title of the part of the open book, such as a chapter, that the reader
  // was in when the device went to sleep in the library, or empty.
  static constexpr std::size_t kMostPartBytes = 120;
  std::array<char, kMostPartBytes> partBytes{};
  std::uint8_t partLength = 0;
  std::string_view Part() const noexcept { return {partBytes.data(), partLength}; }
  // Cuts a `title` that is longer than kMostPartBytes at the end of a
  // character.
  void SetPart(std::string_view title) noexcept;
  // The library's page when the device went to sleep there, or an empty place.
  LibraryPlace libraryPlace;
  // The front light's position, from 0 to core::kLightMost.
  std::optional<std::uint8_t> light;
  // Whether the light is on. `light` keeps the position while it is off.
  // Without a value, the light starts at `light`.
  std::optional<bool> lightOn;
  // Whether the device vibrates at a touch.
  std::optional<bool> vibration;
  // The front light's warmth, from 0 to core::kWarmthMost.
  std::optional<std::uint8_t> warmth;
  // The viewer limits the margin to a quarter of the panel's shorter side,
  // which has at most UINT16_MAX pixels.
  static constexpr std::uint16_t kMostMargin = UINT16_MAX / 4;
  std::optional<std::uint16_t> margin = std::nullopt;

  // The exact name of the family of `kind`, in UTF-8, or empty for the default.
  std::array<char, draw::kMostFamilyBytes> familyBytes{};
  std::uint8_t familyLength = 0;
  std::string_view Family() const noexcept { return {familyBytes.data(), familyLength}; }
  // Returns false, and keeps no family, if the name is not valid
  // (draw::ValidFamilyName()).
  bool SetFamily(std::string_view name) noexcept;

  std::string_view Book() const noexcept { return {bookBytes.data(), bookLength}; }
  // Returns false, and keeps no book, if `path` is longer than kMostPathBytes.
  bool SetBook(std::string_view path) noexcept;

  bool operator==(const ReaderSettings& other) const noexcept;
};

}  // namespace bn::reader
