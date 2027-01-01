#pragma once

#include <array>
#include <cstdint>
#include <string_view>
#include <utility>

#include "ui/page_parts.h"

namespace bn::reader {

// The tabs at the top of the library, Settings, and Stats, in the order in
// which they appear (docs/screens.md, The tabs).
enum class LibraryTab : std::uint8_t { kLibrary, kSettings, kStats };
inline constexpr std::array<std::string_view, 3> kLibraryTabs = {"Library", "Settings", "Stats"};

// Returns the tabs for the top of a page, with `shown` as the active one.
constexpr ui::PageTabs TabsOver(LibraryTab shown) noexcept {
  return {.names = kLibraryTabs, .shown = std::to_underlying(shown)};
}

}  // namespace bn::reader
