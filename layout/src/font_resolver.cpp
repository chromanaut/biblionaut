#include "layout/font_resolver.h"

#include <utility>

#include "epub/css.h"
#include "epub/style_values.h"

namespace bn::layout {

std::optional<draw::FaceId> ResolveFace(const draw::FontCatalog& catalog, draw::FamilyId reader, draw::FaceId request,
                                        std::uint16_t size) noexcept {
  auto face = catalog.Nearest(request, size);
  if (!face.Valid() && request.family != reader) {
    request.family = reader;
    face = catalog.Nearest(request, size);
  }
  if (!face.Valid()) {
    return std::nullopt;
  }
  return draw::FaceId{request.family, face.Style()};
}

draw::FaceId RequestRun(draw::FamilyId reader, BodyClass body, const epub::RunStyle& run) noexcept {
  using draw::FaceRole;
  using epub::CssFamilyClass;
  auto family = reader;
  bool italic = (run.bits & epub::kTextItalic) != 0;
  if (run.familyClass == std::to_underlying(CssFamilyClass::kMono)) {
    family = {FaceRole::kMono};
  } else if (run.familyClass == std::to_underlying(CssFamilyClass::kScript)) {
    italic = !italic;
  } else if (body != BodyClass::kUndetermined && run.familyClass <= std::to_underlying(CssFamilyClass::kSans)) {
    // Unnamed text counts as serif. Only the opposite class needs a substitute.
    const bool sans = run.familyClass == std::to_underlying(CssFamilyClass::kSans);
    if (sans != (body == BodyClass::kSans)) {
      family = {reader.kind == FaceRole::kSans ? FaceRole::kSerif : FaceRole::kSans};
    }
  }
  const auto style =
      static_cast<std::uint8_t>(((run.bits & epub::kTextBold) != 0 ? draw::kBold : 0U) | (italic ? draw::kItalic : 0U));
  return {family, style};
}

std::optional<draw::FaceId> ResolveRun(const draw::FontCatalog& catalog, draw::FamilyId reader, BodyClass body,
                                       const epub::RunStyle& run, std::uint16_t size) noexcept {
  return ResolveFace(catalog, reader, RequestRun(reader, body, run), size);
}

}  // namespace bn::layout
