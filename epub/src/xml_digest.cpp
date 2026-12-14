#include "epub/xml_digest.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <span>

#include "core/checksum.h"
#include "core/text.h"

namespace bn::epub {

void XmlEventDigest::Add(std::string_view bytes) noexcept {
  checksum_ = core::Crc32(core::BytesOf(bytes), checksum_);
  bytes_ += bytes.size();
}

void XmlEventDigest::AddEscaped(std::string_view raw) noexcept {
  // Add each run of characters that need no escaping in one call.
  std::size_t start = 0;
  for (std::size_t i = 0; i < raw.size(); ++i) {
    std::string_view escape;
    switch (raw[i]) {
      case '\\':
        escape = "\\\\";
        break;
      case '\n':
        escape = "\\n";
        break;
      case '\t':
        escape = "\\t";
        break;
      case '\r':
        escape = "\\r";
        break;
      default:
        continue;
    }
    Add(std::string_view(raw.data() + start, i - start));  // Not substr(), which can throw.
    Add(escape);
    start = i + 1;
  }
  Add(std::string_view(raw.data() + start, raw.size() - start));
}

void XmlEventDigest::EndText() noexcept {
  if (inText_) {
    Add("\n");
    inText_ = false;
  }
}

void XmlEventDigest::OnStartElement(std::string_view name, const XmlAttributes& attributes) noexcept {
  EndText();
  Add("(");
  Add(name);
  Add("\n");
  ++events_;
  for (std::size_t i = 0; i < attributes.Count(); ++i) {
    Add("A");
    Add(attributes.Name(i));
    Add(" ");
    AddEscaped(attributes.Value(i));
    Add("\n");
    ++events_;
  }
}

void XmlEventDigest::OnEndElement(std::string_view name) noexcept {
  EndText();
  Add(")");
  Add(name);
  Add("\n");
  ++events_;
}

void XmlEventDigest::OnText(std::string_view text) noexcept {
  if (text.empty()) {
    return;
  }
  if (!inText_) {
    Add("-");
    inText_ = true;
    ++events_;
  }
  AddEscaped(text);
}

void XmlEventDigest::OnEntity(std::string_view name) noexcept {
  EndText();
  Add("&");
  Add(name);
  Add("\n");
  ++events_;
}

void XmlEventDigest::EndDocument() noexcept { EndText(); }

void XmlEventDigest::Reset() noexcept {
  checksum_ = 0;
  events_ = 0;
  bytes_ = 0;
  inText_ = false;
}

bool HasXmlFileEnding(std::string_view name) noexcept {
  constexpr std::array<std::string_view, 6> kEndings = {".xhtml", ".html", ".htm", ".xml", ".opf", ".ncx"};
  return std::ranges::any_of(kEndings,
                             [name](std::string_view ending) { return core::EndsWithButForCase(name, ending); });
}

}  // namespace bn::epub
