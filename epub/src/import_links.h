#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "epub/import_sources.h"
#include "epub/segment.h"
#include "epub/xml.h"

// Where the chapter importer (epub/chapter_import.h) finds the reference that
// a link or a picture makes, and where a link leads; used only by this part's
// own sources.

namespace bn::epub {

// Finds the value of an `href`, with or without a prefix (`xlink:href`).
// Returns false if the element has none.
bool FindHref(const XmlAttributes& attributes, std::string_view& value) noexcept;

// Finds the `href` of an `a`, without the white space around it. Returns
// false where the element has none, or one of nothing but white space, which
// makes it no link.
bool LinkHref(const XmlAttributes& attributes, std::string_view& href) noexcept;

// Where a link leads: out of the book, or to a chapter of it, and there to the
// place whose name the link's `place` holds, of `placeFill` bytes, or to the
// chapter's start where it holds none; whether it is a note reference; and
// whether the place's name was too long to keep, so that the link leads to the
// chapter's start instead.
struct LinkTarget {
  LinkKind kind = LinkKind::kOutside;
  bool placeTooLong = false;
  std::uint16_t chapter = 0;
  std::size_t placeFill = 0;
};

// Where the link of an `a` with `attributes` and `href` (LinkHref()) leads,
// from the document whose path in the book is `document`. `chapters` numbers
// the book's chapters, and a link leads out of the book where it is null.
// Resolves the path that `href` names in `scratch`, which holds a book's
// longest path, and writes the name of the place it leads to in `place`.
//
// A reference that names no file leads to the document itself. A document
// whose path no reference resolves to, such as one that begins with '/', is
// no chapter that the importer can know, so a link to it leads out of the
// book. An `a` that a book marks as a note reference (`epub:type="noteref"`
// or `role="doc-noteref"`) is one, and so is a link to a chapter that is not
// in the book's reading order. An explicit backlink takes precedence over both.
LinkTarget ResolveLink(const XmlAttributes& attributes, std::string_view href, std::string_view document,
                       const BookChapters* chapters, std::span<char> scratch, std::span<char> place) noexcept;

}  // namespace bn::epub
