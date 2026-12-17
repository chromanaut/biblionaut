#include "import_pictures.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "core/text.h"
#include "core/utf8.h"
#include "epub/book_path.h"
#include "epub/import_sources.h"
#include "epub/segment.h"
#include "epub/style_stack.h"
#include "epub/style_values.h"
#include "epub/xml.h"
#include "import_links.h"
#include "names.h"

namespace bn::epub {

ElementPicture ReadPicture(std::string_view name, const XmlAttributes& attributes, const ElementStyle& said,
                           const BookPictures* pictures, std::string_view document, std::span<char> scratch) noexcept {
  ElementPicture picture;
  // Which of the book's pictures: the file that an `img`'s `src` or an
  // `image`'s `href` names, relative to the document's folder.
  std::string_view source;
  if (SameButForCase(name, "img")) {
    static_cast<void>(attributes.Find("src", source));
  } else {
    static_cast<void>(FindHref(attributes, source));
  }
  if (pictures != nullptr) {
    const std::size_t length = ResolveBookPath(BookDirectory(document), source, scratch);
    picture.number = length == 0 ? kSegmentNoPicture : pictures->PictureNumber({scratch.data(), length});
  }
  // Its size as the book's styles declare it, or else as its attributes do.
  std::string_view value;
  if (said.hasWidth) {
    picture.width = said.width;
  } else if (attributes.Find("width", value)) {
    static_cast<void>(AttributeLength(value, picture.width));
  }
  if (said.hasHeight) {
    picture.height = said.height;
  } else if (attributes.Find("height", value)) {
    static_cast<void>(AttributeLength(value, picture.height));
  }
  // Its alternative text, as much as the importer keeps, ending at a character
  // boundary.
  std::string_view alt;
  static_cast<void>(attributes.Find("alt", alt));
  picture.alt = core::Part(alt, 0, core::WholeCharacterBytes(alt, kSegmentMostName));
  return picture;
}

bool AttributeLength(std::string_view value, StyleLength& length) noexcept {
  while (!value.empty() && core::IsXmlSpace(value.front())) {
    value.remove_prefix(1);
  }
  while (!value.empty() && core::IsXmlSpace(value.back())) {
    value.remove_suffix(1);
  }
  constexpr std::uint32_t kMost = 1'000'000;  // Far more than a length holds, with room to multiply.
  std::uint32_t whole = 0;
  std::uint32_t thousandths = 0;  // Of the fraction.
  std::size_t at = 0;
  for (; at < value.size() && core::IsAsciiDigit(value[at]); ++at) {
    whole = std::min(kMost, (whole * 10U) + static_cast<std::uint32_t>(value[at] - '0'));
  }
  if (at < value.size() && value[at] == '.') {
    std::uint32_t scale = 100;
    for (++at; at < value.size() && core::IsAsciiDigit(value[at]); ++at) {
      thousandths += static_cast<std::uint32_t>(value[at] - '0') * scale;
      scale /= 10U;
    }
  }
  const std::string_view unit = core::Part(value, at, value.size());
  const bool percent = unit == "%";
  if (!(unit.empty() || percent || SameButForCase(unit, "px"))) {
    return false;
  }
  // Eighths of a pixel, or 64ths of a percent.
  const std::uint32_t parts = percent ? 64U : 8U;
  const std::uint32_t amount = std::min<std::uint32_t>((whole * parts) + ((thousandths * parts) / 1000U), 32767);
  length = {};
  (percent ? length.percent : length.px) = static_cast<std::int16_t>(amount);
  return true;
}

}  // namespace bn::epub
