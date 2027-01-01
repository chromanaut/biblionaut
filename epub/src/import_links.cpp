#include "import_links.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "core/text.h"
#include "epub/book_path.h"
#include "epub/import_sources.h"
#include "epub/xml.h"
#include "names.h"

namespace bn::epub {

bool FindHref(const XmlAttributes& attributes, std::string_view& value) noexcept {
  if (attributes.Find("href", value)) {
    return true;
  }
  for (std::size_t i = 0; i < attributes.Count(); ++i) {
    if (XmlLocalName(attributes.Name(i)) == "href") {
      value = attributes.Value(i);
      return true;
    }
  }
  return false;
}

bool LinkHref(const XmlAttributes& attributes, std::string_view& href) noexcept {
  std::string_view found;
  if (!FindHref(attributes, found)) {
    return false;
  }
  while (!found.empty() && core::IsXmlSpace(found.front())) {
    found.remove_prefix(1);
  }
  while (!found.empty() && core::IsXmlSpace(found.back())) {
    found.remove_suffix(1);
  }
  if (found.empty()) {
    return false;
  }
  href = found;
  return true;
}

LinkTarget ResolveLink(const XmlAttributes& attributes, std::string_view href, std::string_view document,
                       const BookChapters* chapters, std::span<char> scratch, std::span<char> place) noexcept {
  LinkTarget target;
  // An `href` without a file name leads to this document. `document` is the
  // name of the document's ZIP entry, which may begin with '/'. ChapterNumber()
  // accepts only paths in the form that ResolveBookPath() returns, which never
  // begin with '/', so such a link leads out of the book.
  std::string_view path = document;
  if (href.front() != '#' && href.front() != '?') {
    const std::size_t length = ResolveBookPath(BookDirectory(document), href, scratch);
    path = {scratch.data(), length};
  } else if (!path.empty() && path.front() == '/') {
    path = {};
  }
  bool linear = true;
  const std::uint16_t chapter =
      chapters == nullptr || path.empty() ? kNoChapterNumber : chapters->ChapterNumber(path, linear);
  if (chapter == kNoChapterNumber) {
    return target;  // The link leads out of the book.
  }
  target.chapter = chapter;
  target.kind = linear ? LinkKind::kInside : LinkKind::kInferredNote;
  for (std::size_t i = 0; i < attributes.Count(); ++i) {
    const auto name = attributes.Name(i);
    const auto value = attributes.Value(i);
    const bool type = IsPrefixedType(name);
    if ((type && HasWord(value, "backlink")) || (name == "role" && HasWord(value, "doc-backlink"))) {
      target.kind = LinkKind::kBacklink;
      break;
    }
    if ((type && HasWord(value, "noteref")) || (name == "role" && HasWord(value, "doc-noteref"))) {
      target.kind = LinkKind::kNote;
    }
  }
  target.placeFill = ReferenceFragment(href, place);
  const std::size_t hash = href.find('#');
  target.placeTooLong = target.placeFill == 0 && hash != std::string_view::npos && hash + 1 < href.size();
  return target;
}

}  // namespace bn::epub
