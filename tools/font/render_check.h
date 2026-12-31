#pragma once

#include <cstdint>
#include <span>

// The render check: finds out what drawing glyphs from a font file costs
// where it runs, and whether the pictures are the same everywhere.
//
// It draws the printable ASCII characters of a font file at each of several
// sizes, each as the font builder draws a glyph for a fonts image
// (fonts/glyph.h): FreeType's light hinting, the stem alignment, FreeType's
// rasterizer, four levels of ink. For each font it reports:
//
//   - how much memory FreeType holds once the face is open, after its first
//     glyph (when its hinter has examined the face), and at its peak, and
//     the largest block it requested;
//   - how long a glyph takes, on the first pass over the characters and on
//     the later ones, and how the time divides among the steps;
//   - how many glyphs had stems to align;
//   - a checksum of each glyph's picture and measurements, and one checksum
//     of them all.
//
// The same code runs in `bn-font render-check` on a desktop and in a
// firmware built with BN_RENDER_CHECK on a device
// (app/firmware/main/render_check.h). The lines with checksums are the same
// wherever the pictures are, so comparing a device's lines with the
// desktop's shows whether the device draws what bn-font draws.
//
// The memory figures count what FreeType requests through its own memory
// functions. They leave out the heap's own cost for each block, the stack,
// and what the stem alignment and the picture's bytes use, which the code
// around FreeType allocates.

namespace bn::font_tool {

// What the check needs from where it runs.
struct RenderCheckHost {
  // The time in microseconds since some moment.
  std::uint64_t (*nowUs)() noexcept = nullptr;
  // Reports one line, which has no line ending.
  void (*say)(const char* line) noexcept = nullptr;
  // Called between passes, so that a device can let its other tasks run.
  // May be null.
  void (*rest)() noexcept = nullptr;
  // Starts a profile of what the processor runs, or stops it and reports it
  // under `name`. May be null.
  void (*profile)(const char* name, bool start) noexcept = nullptr;
  // How often the processor has gone to flash so far, because its cache
  // lacked what it needed. May be null.
  struct CacheCounts {
    std::uint32_t codeMisses = 0;
    std::uint32_t dataMisses = 0;
  };
  CacheCounts (*cache)() noexcept = nullptr;
};

// A font file in memory that stays where it is during the check.
struct RenderCheckFont {
  const char* name = "";
  std::span<const std::uint8_t> bytes;
};

// The characters the check draws, first to last.
inline constexpr std::uint32_t kRenderCheckFirst = 0x21;
inline constexpr std::uint32_t kRenderCheckLast = 0x7E;

// Checks `font` at each of `sizes`, in pixels per em, with `passes` passes
// over the characters at each size (at least one). Returns false if FreeType
// could not open the font or draw one of the characters.
bool RunRenderCheck(const RenderCheckHost& host, const RenderCheckFont& font, std::span<const std::uint16_t> sizes,
                    int passes) noexcept;

}  // namespace bn::font_tool
