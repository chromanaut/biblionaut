#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace bn::font_tool {

inline constexpr std::size_t kShapingTables = 4096;

// A single worker owns the shaping libraries. Resize follows realloc,
// including freeing on size zero. No fallback to the application's heap.
struct ShapeMemory {
  void* context;
  void* (*resize)(void*, void*, std::size_t);
};

// Map each UTF-8 byte to its visual run position. Use this only to
// order whole words. ShapeLine handles ordering inside a word.
bool VisualPositions(ShapeMemory memory, std::string_view text, bool rtl, std::span<std::uint16_t> positions) noexcept;

struct PositionedGlyph {
  std::uint32_t glyph;
  std::uint32_t cluster;  // Byte offset in the original UTF-8 paragraph.
  std::int32_t x;         // Baseline-relative origin in 26.6 pixels, y up.
  std::int32_t y;
  std::int32_t advance;
};

enum class ShapeStatus : std::uint8_t { kOk, kInvalid, kNoRoom, kMissingGlyph, kFailed };

struct ShapedLine {
  ShapeStatus status = ShapeStatus::kInvalid;
  std::size_t count = 0;
  std::int32_t advance = 0;
  bool rtl = false;
};

// Resolve direction and script on the whole paragraph before restricting
// visual order to [begin,end). Both offsets must be character boundaries.
// The caller supplies one complete, immutable font. On failure none of the
// output is usable. This check is single-threaded (HB_TINY).
ShapedLine ShapeLine(ShapeMemory memory, std::span<const std::uint8_t> file, unsigned pixels,
                     std::string_view paragraph, std::size_t begin, std::size_t end,
                     std::span<PositionedGlyph> output) noexcept;

}  // namespace bn::font_tool
