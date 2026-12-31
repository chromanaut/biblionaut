#pragma once

#include <array>
#include <cstdint>
#include <string_view>
#include <utility>

#include "ui/page_parts.h"

namespace bn::reader {

// The screens beside the library that the tabs at the top of each lead to
// (docs/screens.md), in the order that the tabs have them.
enum class LibraryTab : std::uint8_t { kLibrary, kSettings, kStats };
inline constexpr std::array<std::string_view, 3> kLibraryTabs = {"Library", "Settings", "Stats"};

// The tabs over the screen of `shown`.
constexpr ui::PageTabs TabsOver(LibraryTab shown) noexcept {
  return {.names = kLibraryTabs, .shown = std::to_underlying(shown)};
}

}  // namespace bn::reader
