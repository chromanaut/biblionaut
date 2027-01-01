#pragma once

#include <array>
#include <cstdint>
#include <string_view>
#include <utility>

#include "epub/css.h"

// The parsers in css_selectors.h and css_declarations.h report to a Sink. Only
// this part's own sources use this header.

namespace bn::epub::css {

// The handler to report to, and the counts to update. The counts are null for a
// `style` attribute.
struct Sink {
  CssHandler& handler;
  std::uint32_t* declarations = nullptr;
  std::array<std::uint32_t, kCssDroppedKinds>* dropped = nullptr;

  void Drop(CssDropped what, std::string_view text) const noexcept {
    if (dropped != nullptr) {
      ++(*dropped)[std::to_underlying(what)];
    }
    handler.OnDropped(what, text);
  }

  void Declare(CssProperty property, const CssValue& value, bool important) const noexcept {
    if (declarations != nullptr) {
      ++*declarations;
    }
    handler.OnDeclaration({.property = property, .value = value, .important = important});
  }
};

}  // namespace bn::epub::css
