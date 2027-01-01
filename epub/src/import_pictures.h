#pragma once

#include <cstdint>
#include <span>
#include <string_view>

#include "epub/import_sources.h"
#include "epub/segment.h"
#include "epub/style_stack.h"
#include "epub/style_values.h"
#include "epub/xml.h"

// Reads the element of a picture for the chapter importer
// (epub/chapter_import.h). Only this part's own sources use this header.
// docs/chapter-import.md (Pictures) explains the rules.

namespace bn::epub {

// The picture that an `img` or an `image` element declares. `number` is the
// picture's number in the book, or kSegmentNoPicture. `alt` is the alternative
// text, cut at a character boundary to at most kSegmentMostName bytes, and
// points into the element's attributes.
struct ElementPicture {
  std::uint16_t number = kSegmentNoPicture;
  StyleLength width;
  StyleLength height;
  std::string_view alt;
};

// Reads the element `name`. `said` is the style that the element resolves to. A
// width or a height in `said` takes precedence over the attribute. `pictures`
// finds the book's pictures. If it is null, the result's `number` is
// kSegmentNoPicture. `document` is the path in the book of the document that
// holds the element. ReadPicture() writes the picture's resolved path to
// `scratch`, which needs room for kMaxBookPath bytes.
ElementPicture ReadPicture(std::string_view name, const XmlAttributes& attributes, const ElementStyle& said,
                           const BookPictures* pictures, std::string_view document, std::span<char> scratch) noexcept;

// Reads a `width` or `height` attribute: a number of CSS pixels, with or
// without `px` after it, or a percentage. The number may have a fraction, and
// the value may have white space around it. Returns false for any other value.
// Reduces a number that is too large for StyleLength to the largest that fits.
// Reads an empty value, or a unit without a number, as zero, which means that
// the picture declares no length.
bool AttributeLength(std::string_view value, StyleLength& length) noexcept;

}  // namespace bn::epub
