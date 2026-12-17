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
  for (std::size_t i = 0; i < attributes.Count(); ++i) {
    const std::string_view name = attributes.Name(i);
    if ((IsPrefixedType(name) && HasWord(attributes.Value(i), "noteref")) ||
        (name == "role" && HasWord(attributes.Value(i), "doc-noteref"))) {
      target.note = true;
    }
  }
  // Which file: a reference that names no file leads to this document. The
  // document's path is the name of its entry in the book's ZIP file.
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
    return target;  // Out of the book.
  }
  target.outside = false;
  target.chapter = chapter;
  target.note = target.note || !linear;
  target.placeFill = ReferenceFragment(href, place);
  const std::size_t hash = href.find('#');
  target.placeTooLong = target.placeFill == 0 && hash != std::string_view::npos && hash + 1 < href.size();
  return target;
}

}  // namespace bn::epub
