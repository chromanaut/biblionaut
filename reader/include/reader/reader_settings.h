#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

#include "draw/font.h"
#include "layout/reading_choices.h"

namespace bn::reader {

// Names for diagnostics. The menu supplies its own labels.
const char* FaceKindName(draw::FaceRole kind) noexcept;

// What the screen shows while the device sleeps, under a line that says
// how to wake it.
enum class SleepScreen : std::uint8_t {
  kCover = 0,  // The book's cover; for a book with no cover, the plain page.
  kBand,       // The page shown, with a band across its foot.
  kPlain,      // A page with the book's title and the chapter.
};

// "the cover", "a band over the page" or "a plain page".
const char* SleepScreenName(SleepScreen screen) noexcept;

// A complete record for one card. The size step travels between devices
// even when their fonts use different pixel sizes for the same step.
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

  // The exact UTF-8 name in the chosen class, or empty for the default.
  std::array<char, draw::kMostFamilyBytes> familyBytes{};
  std::uint8_t familyLength = 0;
  std::string_view Family() const noexcept { return {familyBytes.data(), familyLength}; }
  bool SetFamily(std::string_view name) noexcept;

  std::string_view Book() const noexcept { return {bookBytes.data(), bookLength}; }
  // Keeps `path` as the open book's. Returns false, and keeps no book, if
  // the path is longer than kMostPathBytes.
  bool SetBook(std::string_view path) noexcept;

  bool operator==(const ReaderSettings& other) const noexcept;
};

}  // namespace bn::reader
