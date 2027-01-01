#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "epub/import_sources.h"
#include "epub/segment.h"
#include "epub/xml.h"

// Reads the address in a link or a picture, and finds the target of a link, for
// the chapter importer (epub/chapter_import.h). Only this part's own
// sources use this header. docs/chapter-import.md (Links) explains the rules.

namespace bn::epub {

// Finds the value of an `href`, with or without a prefix (`xlink:href`).
// Returns false if the element has none.
bool FindHref(const XmlAttributes& attributes, std::string_view& value) noexcept;

// Finds the `href` of an `a`, without the white space around it. Returns false
// if the element has no `href`, or only white space in it: the `a` is then not
// a link.
bool LinkHref(const XmlAttributes& attributes, std::string_view& href) noexcept;

// The target of a link.
struct LinkTarget {
  LinkKind kind = LinkKind::kOutside;
  bool placeTooLong = false;  // The place's name did not fit, so the link leads to the chapter's start.
  std::uint16_t chapter = 0;
  std::size_t placeFill = 0;  // The length of the place's name, or 0 for the chapter's start.
};

// Finds where the link of an `a` leads, and writes the name of the place in the
// chapter to `place`. `href` is the value that LinkHref() found. `document` is
// the path in the book of the document that holds the link. `chapters` finds
// the book's chapters. If it is null, every link leads out of the book.
// ResolveLink() writes the resolved path to `scratch`, which needs room for
// kMaxBookPath bytes.
LinkTarget ResolveLink(const XmlAttributes& attributes, std::string_view href, std::string_view document,
                       const BookChapters* chapters, std::span<char> scratch, std::span<char> place) noexcept;

}  // namespace bn::epub
