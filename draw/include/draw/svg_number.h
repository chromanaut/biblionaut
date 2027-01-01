#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "core/text.h"
#include "draw/fixed.h"

namespace bn::draw {

// A number from the text of an SVG file, in 1/2^32ths. That is finer than the
// types in fixed.h, so one parsed value can become a coordinate, a scale
// factor, or an angle. Its magnitude is at most 2^30.
using Number = std::int64_t;
inline constexpr Number kNumberOne = 4294967296;

// Parses a number in SVG syntax, a character at a time: "12", "-.5", "+3.25",
// "1e3", "2.5E-2". Pass it characters until Take() rejects one, which is not
// part of the number. So "1.5.5" and "10-5" are two numbers each, as SVG
// specifies, and a number may arrive in pieces.
//
// It keeps a fixed number of significant digits, and does no division.
class SvgNumber {
 public:
  // Prepares to parse another number.
  void Reset() noexcept { *this = SvgNumber(); }

  // Accepts `c` if it continues the number. Otherwise returns false: the number
  // has ended, and `c` belongs to what follows.
  [[nodiscard]] bool Take(char c) noexcept;

  // Returns whether the accepted characters form a number. "1", "1.", and ".5"
  // do, and "-", ".", and "1e" do not.
  bool Valid() const noexcept;

  // Returns the number. If it is too large, returns the largest value that
  // fits, and sets `clamped`. It applies the exponent to the digits before it
  // clamps, so "99999999999e-9" is just under 100. Leading zeros do not count
  // as significant digits. It drops digits that are too small to matter.
  Number Value(bool& clamped) const noexcept;

 private:
  enum class Stage : std::uint8_t {
    kStart,
    kSign,          // After a sign.
    kWhole,         // After a digit before the point.
    kPoint,         // After a point that follows digits.
    kLonePoint,     // After a point without digits before it.
    kFraction,      // After a digit that follows the point.
    kExponentMark,  // After the "e".
    kExponentSign,
    kExponent,
  };

  bool TakeExponentMark(char c) noexcept;

  Stage stage_ = Stage::kStart;
  bool negative_ = false;
  bool exponentNegative_ = false;
  std::uint8_t kept_ = 0;
  std::int32_t exponent_ = 0;
  std::int32_t point_ = 0;  // The number of decimal places from the first significant digit to the point.
  // At most ten digits before the point fit. Value() uses another twelve after
  // it.
  std::array<std::uint8_t, 22> digits_{};
};

// Convert a Number to a length or a position, to a scale factor, and from
// degrees to an angle.
Fixed FixedOf(Number number, bool& clamped) noexcept;
Coefficient CoefficientOf(Number number, bool& clamped) noexcept;
Angle AngleOfDegrees(Number number) noexcept;

// Parses the number at `text[at]`, and moves `at` past it. Returns false, and
// does not change `at`, if no number begins there.
[[nodiscard]] bool ScanNumber(std::string_view text, std::size_t& at, Number& number, bool& clamped) noexcept;

// Returns whether `c` is white space in SVG, which is the same as ASCII white
// space.
constexpr bool IsSvgSpace(char c) noexcept { return core::IsAsciiSpace(c); }

// Moves `at` past the white space at `text[at]`.
constexpr void SkipSvgSpace(std::string_view text, std::size_t& at) noexcept {
  while (at < text.size() && IsSvgSpace(text[at])) {
    ++at;
  }
}

// Moves `at` past the separator of two numbers: white space, and at most one
// comma with white space after it.
constexpr void SkipSvgSeparator(std::string_view text, std::size_t& at) noexcept {
  SkipSvgSpace(text, at);
  if (at < text.size() && text[at] == ',') {
    ++at;
    SkipSvgSpace(text, at);
  }
}

}  // namespace bn::draw
