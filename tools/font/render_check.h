#pragma once

#include <cstdint>
#include <span>

// The render check measures the time and the memory needed to draw glyphs from
// a font file, and shows whether a device draws the same bitmaps as `bn-font
// build`.
//
// It draws the printable ASCII characters at each size, one at a time and in
// batches (fonts/glyph.h), and reports FreeType's memory, the time per glyph,
// and a checksum of each glyph. The same code runs in `bn-font render-check`
// and in a firmware built with BN_RENDER_CHECK, so compare the checksum lines
// of the two.
//
// The memory figures count only FreeType's own requests. They exclude the
// heap's overhead, the stack, and the memory for stem alignment and bitmaps.
//
// docs/render-check.md describes the check and its output.

namespace bn::font_tool {

// The functions that the check needs from a desktop or a device.
struct RenderCheckHost {
  // Returns the time in microseconds since a fixed moment.
  std::uint64_t (*nowUs)() noexcept = nullptr;
  // Logs one line, and adds the line ending.
  void (*say)(const char* line) noexcept = nullptr;
  // Lets a device's other tasks run between passes. May be null.
  void (*rest)() noexcept = nullptr;
  // Starts a profile of the processor, or stops it and logs it under `name`.
  // May be null.
  void (*profile)(const char* name, bool start) noexcept = nullptr;
  // The processor's cache misses so far, each of which reads flash.
  struct CacheCounts {
    std::uint32_t codeMisses = 0;
    std::uint32_t dataMisses = 0;
  };
  // Returns the cache misses so far. May be null.
  CacheCounts (*cache)() noexcept = nullptr;
};

// A font file in memory. The bytes must not move during the check.
struct RenderCheckFont {
  const char* name = "";
  std::span<const std::uint8_t> bytes;
};

// The first and the last character that the check draws.
inline constexpr std::uint32_t kRenderCheckFirst = 0x21;
inline constexpr std::uint32_t kRenderCheckLast = 0x7E;

// Checks `font` at each of `sizes`, in pixels per em, with `passes` passes
// over the characters at each size (at least one). Returns false if FreeType
// cannot open the font or draw a character.
bool RunRenderCheck(const RenderCheckHost& host, const RenderCheckFont& font, std::span<const std::uint16_t> sizes,
                    int passes) noexcept;

}  // namespace bn::font_tool
