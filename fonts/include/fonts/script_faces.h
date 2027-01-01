#pragma once

#include <array>
#include <cstdint>
#include <string_view>

namespace bn::fonts {

// The built-in script fonts, in the order of their slots in the fonts partition
// (draw/builtin_face.h). Each has the main Unicode block of its script, the
// size of its slot in flash sectors, and the name of its font.
//
// The order and the sizes are part of the partition's format. The code finds a
// slot by these sizes, and never by the length of a file in flash.
struct ScriptFace {
  std::uint16_t first;
  std::uint16_t last;
  std::uint16_t sectors;
  std::string_view name;
};
inline constexpr std::array<ScriptFace, 15> kScripts{{
    {0x0590, 0x05ff, 5, "NotoSansHebrew"},
    {0x0600, 0x06ff, 39, "NotoNaskhArabic"},
    {0x0900, 0x097f, 45, "NotoSansDevanagari"},
    {0x0980, 0x09ff, 26, "NotoSansBengali"},
    {0x0a00, 0x0a7f, 9, "NotoSansGurmukhi"},
    {0x0a80, 0x0aff, 35, "NotoSansGujarati"},
    {0x0b80, 0x0bff, 12, "NotoSansTamil"},
    {0x0c00, 0x0c7f, 41, "NotoSansTelugu"},
    {0x0c80, 0x0cff, 34, "NotoSansKannada"},
    {0x0d00, 0x0d7f, 19, "NotoSansMalayalam"},
    {0x0e00, 0x0e7f, 6, "NotoSansThai"},
    {0x0e80, 0x0eff, 6, "NotoSansLao"},
    {0x1780, 0x17ff, 17, "NotoSansKhmer"},
    {0x0530, 0x058f, 5, "NotoSansArmenian"},
    {0x10a0, 0x10ff, 9, "NotoSansGeorgian"},
}};
static_assert([] {
  unsigned sectors = 0;
  for (const auto& s : kScripts) {
    sectors += s.sectors;
  }
  return sectors <= 320;
}());
}  // namespace bn::fonts
