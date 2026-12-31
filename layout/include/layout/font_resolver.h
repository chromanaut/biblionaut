#pragma once

#include <cstdint>
#include <optional>

#include "draw/font.h"
#include "epub/segment.h"
#include "layout/reading_choices.h"

namespace bn::layout {

// Resolve a specific request (including screen text) without applying book
// substitutions. Try every applicable style in the requested family before
// falling back to the reader's family. Neither lookup holds any glyphs.
std::optional<draw::FaceId> ResolveFace(const draw::FontCatalog& catalog, draw::FamilyId reader, draw::FaceId request,
                                        std::uint16_t size) noexcept;

// Preserve the book's contrast between family classes when the reader
// substitutes a different family for the body.
draw::FaceId RequestRun(draw::FamilyId reader, BodyClass body, const epub::RunStyle& run) noexcept;
std::optional<draw::FaceId> ResolveRun(const draw::FontCatalog& catalog, draw::FamilyId reader, BodyClass body,
                                       const epub::RunStyle& run, std::uint16_t size) noexcept;

}  // namespace bn::layout
