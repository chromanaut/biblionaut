#include "draw/svg_values.h"

#include <algorithm>
#include <array>
#include <cstddef>

#include "core/text.h"
#include "draw/gray.h"

namespace bn::draw {

namespace {

// The part of `text` from `at` on.
std::string_view From(std::string_view text, std::size_t at) noexcept {
  text.remove_prefix(at);
  return text;
}

// The first `count` bytes of `text`.
std::string_view First(std::string_view text, std::size_t count) noexcept {
  text.remove_suffix(text.size() - count);
  return text;
}

// A number as a whole number of 4096ths, however large.
std::int64_t InFixed(Number number) noexcept {
  constexpr int kShift = 32 - kFixedBits;
  constexpr Number kHalf = 524288;
  return ShiftDown(number + kHalf, kShift);
}

// ---- Colors ----

// A color's name, and the gray that the color looks.
struct NamedColour {
  std::string_view name;
  std::uint8_t gray;
};

// The 147 color keywords of SVG 1.1 ("Recognized color keyword names") and
// CSS's `rebeccapurple`, each with the red, green and blue that the
// specifications give it, in the order that FindNamedColour() searches them:
// by name.
constexpr std::array<NamedColour, 148> kNamedColours = {{
    {.name = "aliceblue", .gray = GrayOf(240, 248, 255)},
    {.name = "antiquewhite", .gray = GrayOf(250, 235, 215)},
    {.name = "aqua", .gray = GrayOf(0, 255, 255)},
    {.name = "aquamarine", .gray = GrayOf(127, 255, 212)},
    {.name = "azure", .gray = GrayOf(240, 255, 255)},
    {.name = "beige", .gray = GrayOf(245, 245, 220)},
    {.name = "bisque", .gray = GrayOf(255, 228, 196)},
    {.name = "black", .gray = GrayOf(0, 0, 0)},
    {.name = "blanchedalmond", .gray = GrayOf(255, 235, 205)},
    {.name = "blue", .gray = GrayOf(0, 0, 255)},
    {.name = "blueviolet", .gray = GrayOf(138, 43, 226)},
    {.name = "brown", .gray = GrayOf(165, 42, 42)},
    {.name = "burlywood", .gray = GrayOf(222, 184, 135)},
    {.name = "cadetblue", .gray = GrayOf(95, 158, 160)},
    {.name = "chartreuse", .gray = GrayOf(127, 255, 0)},
    {.name = "chocolate", .gray = GrayOf(210, 105, 30)},
    {.name = "coral", .gray = GrayOf(255, 127, 80)},
    {.name = "cornflowerblue", .gray = GrayOf(100, 149, 237)},
    {.name = "cornsilk", .gray = GrayOf(255, 248, 220)},
    {.name = "crimson", .gray = GrayOf(220, 20, 60)},
    {.name = "cyan", .gray = GrayOf(0, 255, 255)},
    {.name = "darkblue", .gray = GrayOf(0, 0, 139)},
    {.name = "darkcyan", .gray = GrayOf(0, 139, 139)},
    {.name = "darkgoldenrod", .gray = GrayOf(184, 134, 11)},
    {.name = "darkgray", .gray = GrayOf(169, 169, 169)},
    {.name = "darkgreen", .gray = GrayOf(0, 100, 0)},
    {.name = "darkgrey", .gray = GrayOf(169, 169, 169)},
    {.name = "darkkhaki", .gray = GrayOf(189, 183, 107)},
    {.name = "darkmagenta", .gray = GrayOf(139, 0, 139)},
    {.name = "darkolivegreen", .gray = GrayOf(85, 107, 47)},
    {.name = "darkorange", .gray = GrayOf(255, 140, 0)},
    {.name = "darkorchid", .gray = GrayOf(153, 50, 204)},
    {.name = "darkred", .gray = GrayOf(139, 0, 0)},
    {.name = "darksalmon", .gray = GrayOf(233, 150, 122)},
    {.name = "darkseagreen", .gray = GrayOf(143, 188, 143)},
    {.name = "darkslateblue", .gray = GrayOf(72, 61, 139)},
    {.name = "darkslategray", .gray = GrayOf(47, 79, 79)},
    {.name = "darkslategrey", .gray = GrayOf(47, 79, 79)},
    {.name = "darkturquoise", .gray = GrayOf(0, 206, 209)},
    {.name = "darkviolet", .gray = GrayOf(148, 0, 211)},
    {.name = "deeppink", .gray = GrayOf(255, 20, 147)},
    {.name = "deepskyblue", .gray = GrayOf(0, 191, 255)},
    {.name = "dimgray", .gray = GrayOf(105, 105, 105)},
    {.name = "dimgrey", .gray = GrayOf(105, 105, 105)},
    {.name = "dodgerblue", .gray = GrayOf(30, 144, 255)},
    {.name = "firebrick", .gray = GrayOf(178, 34, 34)},
    {.name = "floralwhite", .gray = GrayOf(255, 250, 240)},
    {.name = "forestgreen", .gray = GrayOf(34, 139, 34)},
    {.name = "fuchsia", .gray = GrayOf(255, 0, 255)},
    {.name = "gainsboro", .gray = GrayOf(220, 220, 220)},
    {.name = "ghostwhite", .gray = GrayOf(248, 248, 255)},
    {.name = "gold", .gray = GrayOf(255, 215, 0)},
    {.name = "goldenrod", .gray = GrayOf(218, 165, 32)},
    {.name = "gray", .gray = GrayOf(128, 128, 128)},
    {.name = "green", .gray = GrayOf(0, 128, 0)},
    {.name = "greenyellow", .gray = GrayOf(173, 255, 47)},
    {.name = "grey", .gray = GrayOf(128, 128, 128)},
    {.name = "honeydew", .gray = GrayOf(240, 255, 240)},
    {.name = "hotpink", .gray = GrayOf(255, 105, 180)},
    {.name = "indianred", .gray = GrayOf(205, 92, 92)},
    {.name = "indigo", .gray = GrayOf(75, 0, 130)},
    {.name = "ivory", .gray = GrayOf(255, 255, 240)},
    {.name = "khaki", .gray = GrayOf(240, 230, 140)},
    {.name = "lavender", .gray = GrayOf(230, 230, 250)},
    {.name = "lavenderblush", .gray = GrayOf(255, 240, 245)},
    {.name = "lawngreen", .gray = GrayOf(124, 252, 0)},
    {.name = "lemonchiffon", .gray = GrayOf(255, 250, 205)},
    {.name = "lightblue", .gray = GrayOf(173, 216, 230)},
    {.name = "lightcoral", .gray = GrayOf(240, 128, 128)},
    {.name = "lightcyan", .gray = GrayOf(224, 255, 255)},
    {.name = "lightgoldenrodyellow", .gray = GrayOf(250, 250, 210)},
    {.name = "lightgray", .gray = GrayOf(211, 211, 211)},
    {.name = "lightgreen", .gray = GrayOf(144, 238, 144)},
    {.name = "lightgrey", .gray = GrayOf(211, 211, 211)},
    {.name = "lightpink", .gray = GrayOf(255, 182, 193)},
    {.name = "lightsalmon", .gray = GrayOf(255, 160, 122)},
    {.name = "lightseagreen", .gray = GrayOf(32, 178, 170)},
    {.name = "lightskyblue", .gray = GrayOf(135, 206, 250)},
    {.name = "lightslategray", .gray = GrayOf(119, 136, 153)},
    {.name = "lightslategrey", .gray = GrayOf(119, 136, 153)},
    {.name = "lightsteelblue", .gray = GrayOf(176, 196, 222)},
    {.name = "lightyellow", .gray = GrayOf(255, 255, 224)},
    {.name = "lime", .gray = GrayOf(0, 255, 0)},
    {.name = "limegreen", .gray = GrayOf(50, 205, 50)},
    {.name = "linen", .gray = GrayOf(250, 240, 230)},
    {.name = "magenta", .gray = GrayOf(255, 0, 255)},
    {.name = "maroon", .gray = GrayOf(128, 0, 0)},
    {.name = "mediumaquamarine", .gray = GrayOf(102, 205, 170)},
    {.name = "mediumblue", .gray = GrayOf(0, 0, 205)},
    {.name = "mediumorchid", .gray = GrayOf(186, 85, 211)},
    {.name = "mediumpurple", .gray = GrayOf(147, 112, 219)},
    {.name = "mediumseagreen", .gray = GrayOf(60, 179, 113)},
    {.name = "mediumslateblue", .gray = GrayOf(123, 104, 238)},
    {.name = "mediumspringgreen", .gray = GrayOf(0, 250, 154)},
    {.name = "mediumturquoise", .gray = GrayOf(72, 209, 204)},
    {.name = "mediumvioletred", .gray = GrayOf(199, 21, 133)},
    {.name = "midnightblue", .gray = GrayOf(25, 25, 112)},
    {.name = "mintcream", .gray = GrayOf(245, 255, 250)},
    {.name = "mistyrose", .gray = GrayOf(255, 228, 225)},
    {.name = "moccasin", .gray = GrayOf(255, 228, 181)},
    {.name = "navajowhite", .gray = GrayOf(255, 222, 173)},
    {.name = "navy", .gray = GrayOf(0, 0, 128)},
    {.name = "oldlace", .gray = GrayOf(253, 245, 230)},
    {.name = "olive", .gray = GrayOf(128, 128, 0)},
    {.name = "olivedrab", .gray = GrayOf(107, 142, 35)},
    {.name = "orange", .gray = GrayOf(255, 165, 0)},
    {.name = "orangered", .gray = GrayOf(255, 69, 0)},
    {.name = "orchid", .gray = GrayOf(218, 112, 214)},
    {.name = "palegoldenrod", .gray = GrayOf(238, 232, 170)},
    {.name = "palegreen", .gray = GrayOf(152, 251, 152)},
    {.name = "paleturquoise", .gray = GrayOf(175, 238, 238)},
    {.name = "palevioletred", .gray = GrayOf(219, 112, 147)},
    {.name = "papayawhip", .gray = GrayOf(255, 239, 213)},
    {.name = "peachpuff", .gray = GrayOf(255, 218, 185)},
    {.name = "peru", .gray = GrayOf(205, 133, 63)},
    {.name = "pink", .gray = GrayOf(255, 192, 203)},
    {.name = "plum", .gray = GrayOf(221, 160, 221)},
    {.name = "powderblue", .gray = GrayOf(176, 224, 230)},
    {.name = "purple", .gray = GrayOf(128, 0, 128)},
    {.name = "rebeccapurple", .gray = GrayOf(102, 51, 153)},
    {.name = "red", .gray = GrayOf(255, 0, 0)},
    {.name = "rosybrown", .gray = GrayOf(188, 143, 143)},
    {.name = "royalblue", .gray = GrayOf(65, 105, 225)},
    {.name = "saddlebrown", .gray = GrayOf(139, 69, 19)},
    {.name = "salmon", .gray = GrayOf(250, 128, 114)},
    {.name = "sandybrown", .gray = GrayOf(244, 164, 96)},
    {.name = "seagreen", .gray = GrayOf(46, 139, 87)},
    {.name = "seashell", .gray = GrayOf(255, 245, 238)},
    {.name = "sienna", .gray = GrayOf(160, 82, 45)},
    {.name = "silver", .gray = GrayOf(192, 192, 192)},
    {.name = "skyblue", .gray = GrayOf(135, 206, 235)},
    {.name = "slateblue", .gray = GrayOf(106, 90, 205)},
    {.name = "slategray", .gray = GrayOf(112, 128, 144)},
    {.name = "slategrey", .gray = GrayOf(112, 128, 144)},
    {.name = "snow", .gray = GrayOf(255, 250, 250)},
    {.name = "springgreen", .gray = GrayOf(0, 255, 127)},
    {.name = "steelblue", .gray = GrayOf(70, 130, 180)},
    {.name = "tan", .gray = GrayOf(210, 180, 140)},
    {.name = "teal", .gray = GrayOf(0, 128, 128)},
    {.name = "thistle", .gray = GrayOf(216, 191, 216)},
    {.name = "tomato", .gray = GrayOf(255, 99, 71)},
    {.name = "turquoise", .gray = GrayOf(64, 224, 208)},
    {.name = "violet", .gray = GrayOf(238, 130, 238)},
    {.name = "wheat", .gray = GrayOf(245, 222, 179)},
    {.name = "white", .gray = GrayOf(255, 255, 255)},
    {.name = "whitesmoke", .gray = GrayOf(245, 245, 245)},
    {.name = "yellow", .gray = GrayOf(255, 255, 0)},
    {.name = "yellowgreen", .gray = GrayOf(154, 205, 50)},
}};

// The longest of those names, "lightgoldenrodyellow".
constexpr std::size_t kLongestColourName = 20;

static_assert(std::ranges::is_sorted(kNamedColours, {}, &NamedColour::name));
static_assert(std::ranges::all_of(kNamedColours,
                                  [](const NamedColour& colour) { return colour.name.size() <= kLongestColourName; }));

// The named color that `text` is, in letters of either case, or null.
const NamedColour* FindNamedColour(std::string_view text) noexcept {
  if (text.size() > kLongestColourName) {
    return nullptr;
  }
  std::array<char, kLongestColourName> lower{};
  std::ranges::transform(text, lower.begin(), core::AsciiLower);
  const std::string_view name(lower.data(), text.size());
  // The first name that does not come before it: eight comparisons at most.
  std::size_t from = 0;
  std::size_t to = kNamedColours.size();
  while (from < to) {
    const std::size_t middle = from + ((to - from) / 2);
    if (kNamedColours[middle].name < name) {
      from = middle + 1;
    } else {
      to = middle;
    }
  }
  return from < kNamedColours.size() && kNamedColours[from].name == name ? &kNamedColours[from] : nullptr;
}

bool HexDigit(char c, std::uint32_t& digit) noexcept {
  if (c >= '0' && c <= '9') {
    digit = static_cast<std::uint32_t>(c - '0');
  } else if (c >= 'a' && c <= 'f') {
    digit = static_cast<std::uint32_t>(c - 'a') + 10;
  } else if (c >= 'A' && c <= 'F') {
    digit = static_cast<std::uint32_t>(c - 'A') + 10;
  } else {
    return false;
  }
  return true;
}

// "#rgb", "#rgba", "#rrggbb" or "#rrggbbaa", without its "#".
bool ParseHex(std::string_view digits, std::uint8_t& gray, std::uint8_t& alpha) noexcept {
  const bool brief = digits.size() == 3 || digits.size() == 4;
  if (!brief && digits.size() != 6 && digits.size() != 8) {
    return false;
  }
  std::array<std::uint32_t, 4> parts = {0, 0, 0, 255};
  const std::size_t count = brief ? digits.size() : digits.size() / 2;
  for (std::size_t part = 0; part < count; ++part) {
    std::uint32_t high = 0;
    std::uint32_t low = 0;
    if (brief) {
      // One digit stands for two identical digits: "f" is "ff".
      if (!HexDigit(digits[part], high)) {
        return false;
      }
      low = high;
    } else if (!HexDigit(digits[2 * part], high) || !HexDigit(digits[(2 * part) + 1], low)) {
      return false;
    }
    parts[part] = (high * 16) + low;
  }
  gray = GrayOf(static_cast<std::uint8_t>(parts[0]), static_cast<std::uint8_t>(parts[1]),
                static_cast<std::uint8_t>(parts[2]));
  alpha = static_cast<std::uint8_t>(parts[3]);
  return true;
}

// A component of a color as written in "rgb(...)": a number from 0 to 255 or
// a percentage, converted to 0 to 255. Or, with `ofOne`, a number from 0 to 1.
bool ScanPart(std::string_view text, std::size_t& at, bool ofOne, std::uint8_t& part) noexcept {
  Number number = 0;
  bool clamped = false;
  if (!ScanNumber(text, at, number, clamped)) {
    return false;
  }
  // In 4096ths, on a scale where 255 stands for the whole.
  std::int64_t value = InFixed(number);
  if (at < text.size() && text[at] == '%') {
    ++at;
    value = (value * 255) / 100;
  } else if (ofOne) {
    value *= 255;
  }
  constexpr std::int64_t kHalf = kFixedOne / 2;
  part = static_cast<std::uint8_t>(std::clamp<std::int64_t>(ShiftDown(value + kHalf, kFixedBits), 0, 255));
  return true;
}

// Parses the contents of the parentheses of "rgb(...)" or "rgba(...)", and
// the parenthesis that closes them: three components, and optionally the
// opacity, separated by spaces, commas or a slash.
bool ParseParts(std::string_view text, std::uint8_t& gray, std::uint8_t& alpha) noexcept {
  std::array<std::uint8_t, 3> parts{};
  std::size_t at = 0;
  for (std::uint8_t& part : parts) {
    SkipSvgSeparator(text, at);
    if (!ScanPart(text, at, false, part)) {
      return false;
    }
  }
  SkipSvgSeparator(text, at);
  std::uint8_t solid = 255;
  if (at < text.size() && text[at] != ')') {
    if (text[at] == '/') {
      ++at;
      SkipSvgSpace(text, at);
    }
    if (!ScanPart(text, at, true, solid)) {
      return false;
    }
    SkipSvgSpace(text, at);
  }
  if (at + 1 != text.size() || text[at] != ')') {
    return false;
  }
  gray = GrayOf(parts[0], parts[1], parts[2]);
  alpha = solid;
  return true;
}

}  // namespace

bool ParseSvgLength(std::string_view text, SvgLength& length, bool& clamped) noexcept {
  text = core::TrimAsciiSpace(text);
  // The unit is the letters at the end, or a percent sign. The parser removes
  // it first, so that it does not read the "e" of "em" as an exponent.
  std::size_t split = text.size();
  while (split > 0 && (core::IsAsciiLetter(text[split - 1]) || text[split - 1] == '%')) {
    --split;
  }
  const std::string_view unit = From(text, split);
  SvgUnit kind = SvgUnit::kNone;
  if (unit.empty()) {
    kind = SvgUnit::kNone;
  } else if (unit == "%") {
    kind = SvgUnit::kPercent;
  } else if (core::SameButForCase(unit, "px")) {
    kind = SvgUnit::kPx;
  } else if (core::SameButForCase(unit, "pt")) {
    kind = SvgUnit::kPt;
  } else if (core::SameButForCase(unit, "pc")) {
    kind = SvgUnit::kPc;
  } else if (core::SameButForCase(unit, "mm")) {
    kind = SvgUnit::kMm;
  } else if (core::SameButForCase(unit, "cm")) {
    kind = SvgUnit::kCm;
  } else if (core::SameButForCase(unit, "in")) {
    kind = SvgUnit::kIn;
  } else if (core::SameButForCase(unit, "em")) {
    kind = SvgUnit::kEm;
  } else if (core::SameButForCase(unit, "ex")) {
    kind = SvgUnit::kEx;
  } else {
    return false;
  }
  const std::string_view digits = First(text, split);
  std::size_t at = 0;
  Number value = 0;
  if (!ScanNumber(digits, at, value, clamped) || at != digits.size()) {
    return false;
  }
  length = {.value = value, .unit = kind};
  return true;
}

bool ParseSvgLengths(std::string_view text, std::span<SvgLength> lengths, std::size_t& count, bool& clamped) noexcept {
  count = 0;
  std::size_t at = 0;
  bool comma = true;  // Commas: none first, and never two in a row.
  while (true) {
    while (at < text.size() && IsSvgSpace(text[at])) {
      ++at;
    }
    if (at == text.size()) {
      // And none last.
      return count > 0 && !comma;
    }
    if (text[at] == ',') {
      if (comma) {
        return false;
      }
      comma = true;
      ++at;
      continue;
    }
    std::size_t end = at;
    while (end < text.size() && !IsSvgSpace(text[end]) && text[end] != ',') {
      ++end;
    }
    if (count == lengths.size() || !ParseSvgLength({text.data() + at, end - at}, lengths[count], clamped)) {
      return false;
    }
    ++count;
    comma = false;
    at = end;
  }
}

Fixed LengthIn(const SvgLength& length, Fixed whole, bool& clamped) noexcept {
  const std::int64_t units = InFixed(length.value);
  switch (length.unit) {
    case SvgUnit::kNone:
    case SvgUnit::kPx:
      return Clamp32(units, clamped);
    case SvgUnit::kPercent: {
      // units * whole / one hundred percent, one part at a time: the length
      // can be 2^43 and the whole 2^31, and their product exceeds 64 bits.
      // The quotient and the remainder have the length's sign, so the two
      // parts round toward zero as the single product would.
      constexpr std::int64_t kHundred = 100 * std::int64_t{kFixedOne};
      return Clamp32(((units / kHundred) * whole) + (((units % kHundred) * whole) / kHundred), clamped);
    }
    case SvgUnit::kPt:
      return Clamp32((units * 4) / 3, clamped);
    case SvgUnit::kPc:
    case SvgUnit::kEm:
      return Clamp32(units * 16, clamped);
    case SvgUnit::kMm:
      // An inch is 25.4 mm and 96 pixels.
      return Clamp32((units * 480) / 127, clamped);
    case SvgUnit::kCm:
      return Clamp32((units * 4800) / 127, clamped);
    case SvgUnit::kIn:
      return Clamp32(units * 96, clamped);
    case SvgUnit::kEx:
      return Clamp32(units * 8, clamped);
  }
  return 0;
}

bool ParseSvgColour(std::string_view text, std::uint8_t& gray, std::uint8_t& alpha) noexcept {
  text = core::TrimAsciiSpace(text);
  if (text.empty()) {
    return false;
  }
  if (text[0] == '#') {
    return ParseHex(From(text, 1), gray, alpha);
  }
  if (text.size() > 4 && core::SameButForCase(First(text, 4), "rgb(")) {
    return ParseParts(From(text, 4), gray, alpha);
  }
  if (text.size() > 5 && core::SameButForCase(First(text, 5), "rgba(")) {
    return ParseParts(From(text, 5), gray, alpha);
  }
  if (core::SameButForCase(text, "transparent")) {
    gray = 0;
    alpha = 0;
    return true;
  }
  if (const NamedColour* const colour = FindNamedColour(text)) {
    gray = colour->gray;
    alpha = 255;
    return true;
  }
  return false;
}

bool ParseSvgPaint(std::string_view text, SvgPaint& paint) noexcept {
  text = core::TrimAsciiSpace(text);
  SvgPaint read;
  if (text.size() > 4 && core::SameButForCase(First(text, 4), "url(")) {
    // A reference, and after its closing parenthesis, the fallback to use if
    // the reference refers to nothing.
    std::size_t at = 4;
    while (at < text.size() && text[at] != ')') {
      ++at;
    }
    if (at == text.size()) {
      return false;
    }
    read.server = true;
    read.kind = SvgPaint::Kind::kNone;
    text = core::TrimAsciiSpace(From(text, at + 1));
    if (text.empty()) {
      paint = read;
      return true;
    }
  }
  if (core::SameButForCase(text, "none")) {
    read.kind = SvgPaint::Kind::kNone;
  } else if (core::SameButForCase(text, "currentcolor")) {
    read.kind = SvgPaint::Kind::kCurrent;
  } else if (core::SameButForCase(text, "inherit") && !read.server) {
    read.kind = SvgPaint::Kind::kInherit;
  } else if (ParseSvgColour(text, read.gray, read.alpha)) {
    read.kind = SvgPaint::Kind::kGray;
  } else {
    return false;
  }
  paint = read;
  return true;
}

bool ParseSvgOpacity(std::string_view text, std::uint8_t& opacity) noexcept {
  text = core::TrimAsciiSpace(text);
  std::size_t at = 0;
  Number number = 0;
  bool clamped = false;
  if (!ScanNumber(text, at, number, clamped)) {
    return false;
  }
  if (at + 1 == text.size() && text[at] == '%') {
    number /= 100;
  } else if (at != text.size()) {
    return false;
  }
  const Number held = std::clamp<Number>(number, 0, kNumberOne);
  constexpr Number kHalf = kNumberOne / 2;
  opacity = static_cast<std::uint8_t>(ShiftDown((held * 255) + kHalf, 32));
  return true;
}

bool ParseSvgViewBox(std::string_view text, SvgBox& box, bool& clamped) noexcept {
  text = core::TrimAsciiSpace(text);
  std::array<Fixed, 4> numbers{};
  std::size_t at = 0;
  for (std::size_t index = 0; index < numbers.size(); ++index) {
    if (index > 0) {
      SkipSvgSeparator(text, at);
    }
    Number number = 0;
    if (!ScanNumber(text, at, number, clamped)) {
      return false;
    }
    numbers[index] = FixedOf(number, clamped);
  }
  if (at != text.size()) {
    return false;
  }
  box = {.x = numbers[0], .y = numbers[1], .width = numbers[2], .height = numbers[3]};
  return true;
}

bool ParseSvgFit(std::string_view text, SvgFit& fit) noexcept {
  text = core::TrimAsciiSpace(text);
  // Up to three words: "defer", which applies to pictures and changes
  // nothing here, then where the box goes, then "meet" or "slice".
  std::array<std::string_view, 3> words{};
  std::size_t count = 0;
  std::size_t at = 0;
  while (at < text.size()) {
    const std::size_t from = at;
    while (at < text.size() && !IsSvgSpace(text[at])) {
      ++at;
    }
    if (count == words.size()) {
      return false;
    }
    words[count] = {text.data() + from, at - from};
    ++count;
    SkipSvgSpace(text, at);
  }
  std::size_t next = 0;
  if (count > 0 && words[0] == "defer") {
    next = 1;
  }
  if (next >= count) {
    return false;
  }

  SvgFit read;
  const std::string_view where = words[next];
  ++next;
  if (where == "none") {
    read.stretch = true;
  } else {
    // For example, "xMid" and "YMax": four letters each.
    if (where.size() != 8 || where[0] != 'x' || where[4] != 'Y') {
      return false;
    }
    const auto align = [](std::string_view part, SvgFit::Align& to) noexcept {
      if (part == "Min") {
        to = SvgFit::Align::kMin;
      } else if (part == "Mid") {
        to = SvgFit::Align::kMid;
      } else if (part == "Max") {
        to = SvgFit::Align::kMax;
      } else {
        return false;
      }
      return true;
    };
    if (!align({where.data() + 1, 3}, read.x) || !align({where.data() + 5, 3}, read.y)) {
      return false;
    }
  }
  if (next < count) {
    if (words[next] == "slice") {
      read.slice = true;
    } else if (words[next] != "meet") {
      return false;
    }
    ++next;
  }
  if (next != count) {
    return false;
  }
  fit = read;
  return true;
}

Matrix FitBox(const SvgBox& box, const SvgBox& space, const SvgFit& fit, bool& clamped) noexcept {
  // Rounds each ratio to the nearest Coefficient, so that a box thousands of
  // units wide still ends within a few hundredths of a pixel of where it
  // should.
  const auto ratio = [](Fixed over, Fixed under) noexcept {
    const std::int64_t by = std::max<Fixed>(under, 1);
    return ((std::int64_t{over} * kCoefficientOne) + (by / 2)) / by;
  };
  // With "meet" the larger ratio can exceed the range of a Coefficient
  // even though the smaller one fits. Clamp only the scales the fit uses.
  std::int64_t across = ratio(space.width, box.width);
  std::int64_t down = ratio(space.height, box.height);
  if (!fit.stretch) {
    across = fit.slice ? std::max(across, down) : std::min(across, down);
    down = across;
  }
  const Coefficient scaleX = Clamp32(across, clamped);
  const Coefficient scaleY = Clamp32(down, clamped);
  // The length of a side of the box once scaled, and where the box goes in
  // the space left over.
  const auto scaled = [](Fixed length, Coefficient by) noexcept {
    constexpr std::int64_t kHalf = kCoefficientOne / 2;
    return ShiftDown((std::int64_t{length} * by) + kHalf, kCoefficientBits);
  };
  const auto placed = [](std::int64_t spare, SvgFit::Align align) noexcept -> std::int64_t {
    switch (align) {
      case SvgFit::Align::kMin:
        return 0;
      case SvgFit::Align::kMid:
        return spare / 2;
      case SvgFit::Align::kMax:
        return spare;
    }
    return 0;
  };
  Matrix matrix;
  matrix.a = scaleX;
  matrix.d = scaleY;
  matrix.e = Clamp32(space.x - scaled(box.x, scaleX) +
                         placed(space.width - scaled(box.width, scaleX), fit.stretch ? SvgFit::Align::kMin : fit.x),
                     clamped);
  matrix.f = Clamp32(space.y - scaled(box.y, scaleY) +
                         placed(space.height - scaled(box.height, scaleY), fit.stretch ? SvgFit::Align::kMin : fit.y),
                     clamped);
  return matrix;
}

}  // namespace bn::draw
