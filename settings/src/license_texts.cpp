#include "settings/license_texts.h"

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <span>
#include <string_view>

namespace bn::reader {

namespace {

// third_party/licenses/texts.cmake writes the four tables during the build.

// The bytes of each different paragraph.
constexpr char kBytes[] = {
#include "license_bytes.inc"
};

// The position of a paragraph in kBytes, and its length. The first paragraph is
// the empty one.
struct Paragraph {
  std::uint16_t begin;
  std::uint16_t size;
};
constexpr Paragraph kParagraphs[] = {
#include "license_paragraphs.inc"
};

// The paragraphs of each text, as indexes into kParagraphs.
constexpr std::uint16_t kNumbers[] = {
#include "license_numbers.inc"
};

// The name of a text, and its part of kNumbers.
struct Entry {
  std::string_view name;
  std::uint16_t first;
  std::uint16_t count;
};
constexpr Entry kTexts[] = {
#include "license_names.inc"
};

// Checks that every index and position is within its table. ParagraphAt()
// relies on this.
constexpr bool Fits() noexcept {
  for (const Paragraph& paragraph : kParagraphs) {
    if (std::size_t{paragraph.begin} + paragraph.size > std::size(kBytes)) {
      return false;
    }
  }
  for (const std::uint16_t number : kNumbers) {
    if (number >= std::size(kParagraphs)) {
      return false;
    }
  }
  for (const Entry& text : kTexts) {
    if (std::size_t{text.first} + text.count > std::size(kNumbers)) {
      return false;
    }
  }
  return true;
}
static_assert(std::size(kBytes) <= UINT16_MAX, "a paragraph's start is 16 bits");
static_assert(Fits(), "the tables of license texts do not agree with each other");

}  // namespace

LicenseText LicenseText::Named(std::string_view name) noexcept {
  for (const Entry& text : kTexts) {
    if (text.name == name) {
      return LicenseText(std::span(kNumbers).subspan(text.first, text.count));
    }
  }
  return {};
}

std::size_t LicenseText::Count() noexcept { return std::size(kTexts); }

std::string_view LicenseText::NameAt(std::size_t index) noexcept {
  return index < std::size(kTexts) ? kTexts[index].name : std::string_view{};
}

std::string_view LicenseText::ParagraphAt(std::size_t index) const noexcept {
  if (index >= numbers_.size()) {
    return {};
  }
  const Paragraph& paragraph = kParagraphs[numbers_[index]];
  return {&kBytes[paragraph.begin], paragraph.size};
}

}  // namespace bn::reader
