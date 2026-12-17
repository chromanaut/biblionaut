#pragma once

#include <cstdint>
#include <span>
#include <string_view>

#include "epub/import_sources.h"
#include "epub/segment.h"
#include "epub/style_stack.h"
#include "epub/style_values.h"
#include "epub/xml.h"

// What the chapter importer (epub/chapter_import.h) reads from a picture's
// element: which of the book's pictures it shows, how large the book declares
// it, and its alternative text; used only by this part's own sources.

namespace bn::epub {

// What an `img` or an `image` says of its picture: which of the book's
// pictures it is, or kSegmentNoPicture; its width and height as the book
// declares them; and its alternative text, as much of it as a segment keeps,
// ending at a character boundary. `alt` points into the element's attributes.
struct ElementPicture {
  std::uint16_t number = kSegmentNoPicture;
  StyleLength width;
  StyleLength height;
  std::string_view alt;
};

// Reads what the element `name` with `attributes` says of its picture, in the
// document whose path in the book is `document`. The picture is the file that
// an `img`'s `src` or an `image`'s `href` names, relative to the document's
// folder; `pictures` numbers the book's pictures, and none is known where it
// is null. Resolves the file's path in `scratch`, which holds a book's longest
// path. The picture's size is the one that the book's styles declare (`said`),
// or else the one that its `width` and `height` attributes do
// (AttributeLength()).
ElementPicture ReadPicture(std::string_view name, const XmlAttributes& attributes, const ElementStyle& said,
                           const BookPictures* pictures, std::string_view document, std::span<char> scratch) noexcept;

// Reads a picture's `width` or `height`: a number of CSS pixels, with or
// without `px` after it, or a percentage, either with or without a fraction,
// and with white space around it. Returns false for anything else. Keeps as
// much of a number as a length holds. A unit with no number before it is a zero
// length, the same as a length that nothing declared.
bool AttributeLength(std::string_view value, StyleLength& length) noexcept;

}  // namespace bn::epub
