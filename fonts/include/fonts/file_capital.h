#pragma once

#include <ft2build.h>  // IWYU pragma: keep (defines FT_FREETYPE_H)
#include FT_FREETYPE_H

#include "layout/file_capital.h"

namespace bn::fonts {
// Run only on the font worker. The caller owns the open face.
bool ProcessCapital(FT_Face face, layout::CapitalJob& job) noexcept;
}  // namespace bn::fonts
