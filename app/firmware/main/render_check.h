#pragma once

// The render check: a firmware that finds out on a device what drawing
// glyphs from font files costs, and what writing to flash costs while the
// firmware runs (docs/render-check.md). Select it when configuring the
// build, and name the font files:
//
//   tools/idf -DBN_RENDER_CHECK=ON "-DBN_RENDER_CHECK_FONTS=/a/Serif.ttf;/a/Sans.otf" build flash
//
// Flashing it writes those font files to the start of the fonts partition
// (render_check_fonts.py), in place of any fonts image. At start, before the
// application, it logs to the console what BN_RENDER_CHECK_RUNS selects, at
// the sizes of BN_RENDER_CHECK_SIZES:
//
//   - check: for each font, what `bn-font render-check` reports on a desktop
//     (tools/font/render_check.h): how long a glyph takes with FreeType's
//     light hinting, the stem alignment and FreeType's rasterizer, one at a
//     time and in batches, how much memory FreeType holds, and a checksum of
//     each glyph's picture, which is the desktop's if the device draws what
//     bn-font draws;
//   - sets, all, list, spread, profile: the glyph trials
//     (tools/font/glyph_trials.h), with how often the processor's cache went
//     to flash, and for profile the addresses that a timer found the
//     processor at;
//   - region: what a face kept open needs of one block that holds all of
//     FreeType's memory (tools/font/resident_face.h), of
//     BN_RENDER_CHECK_REGION bytes;
//   - writes: how long erasing and writing the last megabyte of the fonts
//     partition takes, a sector, a block and a megabyte at a time, and the
//     longest time for which each kept ESP-IDF's timer task from running,
//     which is the task that reads the buttons; and whether what it wrote
//     reads back through a mapping.
//
// It also logs how much of the heap was free before and after, the least
// that was free during the check, and how much stack the check used.
//
// Then the application starts as usual, with no fonts image. Flash the fonts
// image again afterward (fonts-flash). In a normal build this does nothing
// and render_check.cpp is not compiled, so the entry point calls it
// unconditionally.

namespace bn::firmware {

#ifdef BN_RENDER_CHECK

void RunRenderCheck() noexcept;

#else

inline void RunRenderCheck() noexcept {}

#endif

}  // namespace bn::firmware
