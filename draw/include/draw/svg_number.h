#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "core/text.h"
#include "draw/fixed.h"

namespace bn::draw {

// A number parsed from the text of an SVG file, in 1/2^32ths. That is finer
// than any of the types in fixed.h, so one parsed value can serve as a
// coordinate, a scale factor or an angle. Its magnitude is limited to 2^30.
using Number = std::int64_t;
inline constexpr Number kNumberOne = 4294967296;

// Parses one number in SVG syntax, one character at a time: "12", "-.5",
// "+3.25", "1e3", "2.5E-2". The caller passes it characters until it rejects
// one, which is the first character that is not part of the number. So
// "1.5.5" is two numbers, and so is "10-5", as SVG specifies, and a number may
// arrive in pieces.
//
// It keeps a fixed number of significant digits and performs no division.
class SvgNumber {
 public:
  // Starts on a new number.
  void Reset() noexcept { *this = SvgNumber(); }

  // Accepts `c` if it continues the number. Returns false if it does not: the
  // number has then ended, and `c` belongs to whatever follows.
  [[nodiscard]] bool Take(char c) noexcept;

  // Whether the characters accepted so far form a number. "1", "1." and ".5"
  // do; "-", "." and "1e" do not.
  bool Valid() const noexcept;

  // The number. A number too large to hold comes out as the largest value
  // that fits, with `clamped` set. Digits after the point beyond those that can
  // affect the value are dropped. It applies an exponent to the digits as
  // written, before it clamps: "99999999999e-9" is a little under 100, although
  // its digits alone are too large to hold. Leading zeros after the point
  // move the point without using up any of the significant digits.
  Number Value(bool& clamped) const noexcept;

 private:
  enum class Stage : std::uint8_t {
    kStart,
    kSign,          // A sign, and nothing after it yet.
    kWhole,         // Digits before the point.
    kPoint,         // Digits, then the point.
    kLonePoint,     // The point, with no digits before it.
    kFraction,      // Digits after the point.
    kExponentMark,  // The "e".
    kExponentSign,
    kExponent,
  };

  bool TakeExponentMark(char c) noexcept;

  Stage stage_ = Stage::kStart;
  bool negative_ = false;
  bool exponentNegative_ = false;
  std::uint8_t kept_ = 0;
  std::int32_t exponent_ = 0;
  std::int32_t point_ = 0;  // Decimal places from the first significant digit to the point.
  // At most ten whole digits fit. Value() uses another twelve after the point.
  std::array<std::uint8_t, 22> digits_{};
};

// A Number converted to a length or a position, to a scale factor, and, read
// as degrees, to an angle.
Fixed FixedOf(Number number, bool& clamped) noexcept;
Coefficient CoefficientOf(Number number, bool& clamped) noexcept;
Angle AngleOfDegrees(Number number) noexcept;

// Parses the number that begins at `text[at]`, and moves `at` past it.
// Returns false, and leaves `at` unchanged, if no number begins there.
[[nodiscard]] bool ScanNumber(std::string_view text, std::size_t& at, Number& number, bool& clamped) noexcept;

// The characters SVG counts as whitespace between tokens: ASCII's.
constexpr bool IsSvgSpace(char c) noexcept { return core::IsAsciiSpace(c); }

// Moves `at` past the whitespace at `text[at]`.
constexpr void SkipSvgSpace(std::string_view text, std::size_t& at) noexcept {
  while (at < text.size() && IsSvgSpace(text[at])) {
    ++at;
  }
}

// Moves `at` past the whitespace at `text[at]`, and past one comma and the
// whitespace after it, if a comma follows: what separates SVG's numbers.
constexpr void SkipSvgSeparator(std::string_view text, std::size_t& at) noexcept {
  SkipSvgSpace(text, at);
  if (at < text.size() && text[at] == ',') {
    ++at;
    SkipSvgSpace(text, at);
  }
}

}  // namespace bn::draw
