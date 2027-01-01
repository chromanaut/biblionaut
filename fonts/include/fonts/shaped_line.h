#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace bn::fonts {

inline constexpr std::size_t kShapingTables = 4096;

// Shapes text with HarfBuzz (glyphs and their positions) and SheenBidi (the
// order of right-to-left text). docs/fonts.md (Memory for shaped words)
// describes the memory.
//
// Both libraries allocate through global hooks, so only the font worker may
// call these functions, one at a time.

// The heap for one call. `resize` behaves like realloc, and frees at size zero.
// If it returns null, the call fails. HarfBuzz keeps a few tables between calls
// in separate static storage of kShapingTables bytes.
struct ShapeMemory {
  void* context;
  void* (*resize)(void*, void*, std::size_t);
};

// Fills `positions` with the visual position of each byte of a line of at most
// 4,096 bytes. Use this only to order whole words. ShapeLine() orders the
// glyphs inside a word. Returns false on invalid UTF-8, or if memory runs out.
bool VisualPositions(ShapeMemory memory, std::string_view text, bool rtl, std::span<std::uint16_t> positions) noexcept;

struct PositionedGlyph {
  std::uint32_t glyph;
  std::uint32_t cluster;  // The offset of its first byte in the paragraph.
  std::int32_t x;         // Its origin from the baseline's start, in 26.6 pixels, y up.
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

// Shapes the bytes from `begin` to `end` of a paragraph with one font file, and
// writes the glyphs in visual order. The rest of the paragraph gives the
// direction and the context. Both offsets must be at a character boundary.
//
// Returns kInvalid for bad input, which includes a paragraph over 4,096 bytes,
// a font over 16 MiB, and a size over 256 pixels. Returns kNoRoom if `memory`
// or `output` is too small, and kMissingGlyph if the font lacks a character.
// After a failure, do not use `output`.
ShapedLine ShapeLine(ShapeMemory memory, std::span<const std::uint8_t> file, unsigned pixels,
                     std::string_view paragraph, std::size_t begin, std::size_t end,
                     std::span<PositionedGlyph> output) noexcept;

}  // namespace bn::fonts
