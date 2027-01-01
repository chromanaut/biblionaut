#pragma once

#include <cstdint>
#include <optional>

#include "draw/font.h"
#include "epub/segment.h"
#include "layout/reading_choices.h"

namespace bn::layout {

// Returns the face at `size` that best matches `request`, or nothing if the
// catalog has none. Tries the nearest styles in the requested family first
// (draw::FontCatalog::Nearest()), and then those in the family `reader`. It
// does not hold the face.
std::optional<draw::FaceId> ResolveFace(const draw::FontCatalog& catalog, draw::FamilyId reader, draw::FaceId request,
                                        std::uint16_t size) noexcept;

// Returns the family and style in which to draw a run of a book's text, for a
// reader who chose the family `reader`. Text in the class of the book's body
// uses `reader`. If the body is in a serif, text in a sans uses the other kind
// of typeface, and the reverse (docs/face-setting.md, The face of a run). The
// fonts may not have the face.
draw::FaceId RequestRun(draw::FamilyId reader, BodyClass body, const epub::RunStyle& run) noexcept;
// Returns the face at `size` for a run: RequestRun(), and then ResolveFace().
std::optional<draw::FaceId> ResolveRun(const draw::FontCatalog& catalog, draw::FamilyId reader, BodyClass body,
                                       const epub::RunStyle& run, std::uint16_t size) noexcept;

}  // namespace bn::layout
