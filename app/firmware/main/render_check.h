#pragma once

// The render check firmware measures the time and the memory that a device
// needs to draw glyphs from font files, and the time to erase and write flash
// (docs/render-check.md).
//
//   tools/idf -DBN_RENDER_CHECK=ON "-DBN_RENDER_CHECK_FONTS=/a/Serif.ttf;/a/Sans.otf" build flash
//
// Flashing this firmware replaces the fonts image in the fonts partition with
// the named font files. At startup, before the application, the check performs
// the runs in BN_RENDER_CHECK_RUNS at the sizes in BN_RENDER_CHECK_SIZES, and
// logs the results. The run `writes` overwrites the last MiB of the partition.
//
// The application then starts without fonts, so flash the fonts image again
// afterward (fonts-flash).

namespace bn::firmware {

#ifdef BN_RENDER_CHECK

// Runs the check, and returns when it ends. Does nothing in a build without
// BN_RENDER_CHECK.
void RunRenderCheck() noexcept;

#else

inline void RunRenderCheck() noexcept {}

#endif

}  // namespace bn::firmware
