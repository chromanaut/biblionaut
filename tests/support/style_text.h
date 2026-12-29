#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>

#include "epub/css.h"
#include "epub/css_rules.h"
#include "epub/style_values.h"

// How the tests of style sheets and styles write a value as text, and the
// one-property styles they give to the code that takes a cascade's result.

namespace bn::test {

// Writes `amount` in units of `over` as a decimal number: 96 over 64 is "1.5".
inline std::string DecimalText(std::int32_t amount, std::int32_t over) {
  const std::int64_t size = amount < 0 ? -std::int64_t{amount} : amount;
  std::string out = (amount < 0 ? "-" : "") + std::to_string(size / over);
  if (size % over != 0) {
    std::string fraction = std::to_string(1'000'000 + ((size % over) * 1'000'000 / over)).substr(1);
    while (fraction.back() == '0') {
      fraction.pop_back();
    }
    out += "." + fraction;
  }
  return out;
}

// Writes a number that a style sheet's reader reports in thousandths: 1500 is
// "1.5".
inline std::string NumberText(std::int32_t thousandths) { return DecimalText(thousandths, 1000); }

// Writes a length as those of its three amounts that are not zero, with a `+`
// between them: "1.5em+40px"; "0" if all three are zero.
inline std::string LengthText(const epub::StyleLength& length) {
  std::string out;
  const auto add = [&out](std::int32_t amount, std::int32_t over, const char* unit) {
    if (amount != 0) {
      out += (out.empty() ? "" : "+") + DecimalText(amount, over) + unit;
    }
  };
  add(length.em, 64, "em");
  add(length.px, 8, "px");
  add(length.percent, 64, "%");
  return out.empty() ? "0" : out;
}

// Returns what a cascade reports for an element that sets one property to a
// keyword.
inline epub::CssStyle StyleSetting(epub::CssProperty property, epub::CssKeyword keyword) {
  epub::CssStyle style;
  epub::CssValue& value = style.values.at(std::size_t{std::to_underlying(property)});
  value.kind = epub::CssValue::Kind::kKeyword;
  value.keyword = keyword;
  style.set = std::uint64_t{1} << unsigned{std::to_underlying(property)};
  return style;
}

// Returns what a cascade reports for an element that sets one property to a
// length.
inline epub::CssStyle StyleSetting(epub::CssProperty property, std::int32_t number, epub::CssUnit unit) {
  epub::CssStyle style;
  epub::CssValue& value = style.values.at(std::size_t{std::to_underlying(property)});
  value.kind = epub::CssValue::Kind::kLength;
  value.number = number;
  value.unit = unit;
  style.set = std::uint64_t{1} << unsigned{std::to_underlying(property)};
  return style;
}

}  // namespace bn::test
