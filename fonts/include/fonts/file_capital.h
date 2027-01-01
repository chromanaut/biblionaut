#pragma once

#include <ft2build.h>  // IWYU pragma: keep (defines FT_FREETYPE_H)
#include FT_FREETYPE_H

#include "layout/file_capital.h"

namespace bn::fonts {
// Converts an em size to the height of a capital, measures the letters of a
// drop cap, or draws them from a font file, as `job.action` requests
// (layout/file_capital.h). Returns false if the font lacks a letter or the
// capital is too large. Call this only on the font worker.
bool ProcessCapital(FT_Face face, layout::CapitalJob& job) noexcept;
}  // namespace bn::fonts
