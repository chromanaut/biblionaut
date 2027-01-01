#include "epub/document_names.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

#include "core/text.h"
#include "epub/book_path.h"
#include "epub/css.h"
#include "epub/xml.h"

namespace bn::epub {

namespace {

static_assert(DocumentNames::kBytes * 8 == 65536, "16 bits of a hash are the place of one bit");

// Returns the positions of the three bits for a name. Each is 16 bits of the
// name's 48-bit hash, combined with a constant for the kind of name.
std::array<std::uint32_t, 3> Places(std::uint8_t kind, std::uint64_t hash) noexcept {
  constexpr std::array<std::uint32_t, 3> kKinds = {0x0000, 0x5A5A, 0xA5A5};
  const std::uint32_t change = kKinds[kind];
  return {(static_cast<std::uint32_t>(hash) & 0xFFFFU) ^ change,
          (static_cast<std::uint32_t>(hash >> 16U) & 0xFFFFU) ^ change,
          (static_cast<std::uint32_t>(hash >> 32U) & 0xFFFFU) ^ change};
}

}  // namespace

DocumentNames::DocumentNames(std::span<std::uint8_t> memory) noexcept {
  if (memory.size() >= kBytes) {
    bits_ = memory.first(kBytes);
  }
}

void DocumentNames::Clear() noexcept { std::ranges::fill(bits_, std::uint8_t{0}); }

void DocumentNames::Add(Kind kind, std::uint64_t hash) noexcept {
  if (bits_.empty()) {
    return;
  }
  for (const std::uint32_t place : Places(std::to_underlying(kind), hash)) {
    bits_[place / 8] = static_cast<std::uint8_t>(std::uint32_t{bits_[place / 8]} | (1U << (place % 8)));
  }
}

bool DocumentNames::Has(Kind kind, std::uint64_t hash) const noexcept {
  if (bits_.empty()) {
    return true;
  }
  const std::array<std::uint32_t, 3> places = Places(std::to_underlying(kind), hash);
  return std::ranges::all_of(
      places, [this](std::uint32_t place) { return ((std::uint32_t{bits_[place / 8]} >> (place % 8)) & 1U) != 0; });
}

bool DocumentNames::MayMatch(const CssSelector& selector) const noexcept {
  return std::ranges::all_of(selector.compounds, [this](const CssCompound& part) {
    return (part.element.empty() || Has(Kind::kElement, PathHash(part.element))) &&
           (part.id.empty() || Has(Kind::kId, NameHash(part.id))) &&
           std::ranges::all_of(part.classes,
                               [this](std::string_view name) { return Has(Kind::kClass, NameHash(name)); });
  });
}

void DocumentNames::OnStartElement(std::string_view name, const XmlAttributes& attributes) noexcept {
  // PathHash() ignores the case of ASCII letters, as the cascade does for an
  // element's name.
  Add(Kind::kElement, PathHash(name));
  std::string_view value;
  if (attributes.Find("id", value)) {
    Add(Kind::kId, NameHash(value));
  }
  if (!attributes.Find("class", value)) {
    return;
  }
  // Add all of the classes, although the cascade reads only the first
  // CssCascade::kMaxClasses.
  std::size_t start = 0;
  for (std::size_t i = 0; i <= value.size(); ++i) {
    if (i != value.size() && !core::IsAsciiSpace(value[i])) {
      continue;
    }
    if (i != start) {
      Add(Kind::kClass, NameHash(core::Part(value, start, i)));
    }
    start = i + 1;
  }
}

void DocumentNames::OnEndElement(std::string_view /*name*/) noexcept {}
void DocumentNames::OnText(std::string_view /*text*/) noexcept {}
void DocumentNames::OnEntity(std::string_view /*name*/) noexcept {}

}  // namespace bn::epub
