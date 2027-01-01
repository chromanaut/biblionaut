#pragma once

#include <cstdint>

// Fixed-point arithmetic for drawing. The device's processor has no
// floating-point unit, so the drawing code uses only integers.
//
// Each type of number has a resolution that suits its range:
//
//   Fixed        a length or a position, in 1/4096ths of a drawing unit or of
//                a pixel. Up to 524,287 in either direction.
//   Coefficient  a factor for a length, in 1/1,048,576ths. Up to 2,047 in
//                either direction.
//   Unit         a sine, a cosine, or a coordinate of a point on a circle of
//                radius one, in 1/2^30ths.
//   Angle        a fraction of a turn. A full turn is 2^32, so a sum of
//                angles wraps around at a full turn.
//
// All of them are plain integers, so the compiler does not reject one type in
// place of another.
//
// No function here overflows. If a result is too large, the function clamps it
// to the largest value that fits, and sets the caller's `clamped` flag if it
// has that parameter. So the renderer still draws a drawing with a number
// beyond these limits, and the caller can report the number.

namespace bn::draw {

using Fixed = std::int32_t;
inline constexpr int kFixedBits = 12;
inline constexpr Fixed kFixedOne = 4096;
// The limits of a Fixed. They are symmetric, so that negating a value within
// them always fits.
inline constexpr Fixed kFixedMax = INT32_MAX;
inline constexpr Fixed kFixedMin = -INT32_MAX;

using Coefficient = std::int32_t;
inline constexpr int kCoefficientBits = 20;
inline constexpr Coefficient kCoefficientOne = 1048576;

using Unit = std::int32_t;
inline constexpr int kUnitBits = 30;
inline constexpr Unit kUnitOne = 1073741824;

using Angle = std::uint32_t;
inline constexpr Angle kEighthTurn = 536870912;
inline constexpr Angle kQuarterTurn = 1073741824;
inline constexpr Angle kHalfTurn = 2147483648;

struct Point {
  Fixed x = 0;
  Fixed y = 0;

  friend bool operator==(const Point&, const Point&) = default;
};

struct SinCos {
  Unit sin = 0;
  Unit cos = kUnitOne;
};

// Returns `value` divided by two to the power of `bits`, rounded down even if
// it is negative. clang-tidy flags every right shift of a signed number. Before
// C++20, the result for a negative number depended on the compiler. So the
// drawing code makes every such shift here.
constexpr std::int64_t ShiftDown(std::int64_t value, int bits) noexcept {
  return value >> bits;  // NOLINT(bugprone-signed-bitwise)
}
constexpr std::int32_t ShiftDown(std::int32_t value, int bits) noexcept {
  return value >> bits;  // NOLINT(bugprone-signed-bitwise)
}

// Returns `value` clamped to the range from kFixedMin to kFixedMax, which is
// also the range of a Coefficient. Sets `clamped` if the value was outside, and
// never clears it, so that a caller can pass one flag through a whole
// calculation.
std::int32_t Clamp32(std::int64_t value, bool& clamped) noexcept;

// Returns the sine and cosine of an angle, with an error below 5 parts in 100
// million.
SinCos SinCosOf(Angle angle) noexcept;

// Returns the angle of the point (x, y) as seen from (0, 0): 0 along the x
// axis, and a quarter turn along the y axis. The coordinates may have any unit,
// because only their ratio matters. Returns 0 if both are 0.
Angle AngleOf(std::int32_t y, std::int32_t x) noexcept;

// Returns the square root, rounded down.
std::uint32_t SquareRoot(std::uint64_t value) noexcept;

// A transformation of a point from one coordinate system to another:
//
//   x' = a x + c y + e
//   y' = b x + d y + f
//
// The members are in the order of the six numbers of SVG's matrix().
struct Matrix {
  Coefficient a = kCoefficientOne;
  Coefficient b = 0;
  Coefficient c = 0;
  Coefficient d = kCoefficientOne;
  Fixed e = 0;
  Fixed f = 0;

  friend bool operator==(const Matrix&, const Matrix&) = default;
};

// Returns the matrix that applies `inner` first, and then `outer`.
Matrix Multiply(const Matrix& outer, const Matrix& inner, bool& clamped) noexcept;

Point Apply(const Matrix& matrix, Point point, bool& clamped) noexcept;

// Returns a bound on how much `matrix` enlarges a line. The width and the
// height of the transformed line are each at most the line's length times this
// bound. So the transformed line's length is at most the square root of two
// times that product.
Coefficient LargestScale(const Matrix& matrix) noexcept;
// Returns the largest factor by which `matrix` multiplies the length of a line
// in any direction: 1 for a rotation, and the larger factor for a scale. The
// error is at most three millionths. Clamps the result to the largest
// Coefficient.
Coefficient LongestStretch(const Matrix& matrix) noexcept;

Matrix Translation(Fixed x, Fixed y) noexcept;
Matrix Scaling(Coefficient x, Coefficient y) noexcept;
// Rotates about (0, 0), from the x axis toward the y axis.
Matrix Rotation(Angle angle) noexcept;
// Skews: SkewX() adds y times the tangent of the angle to x, and SkewY() adds x
// times the tangent to y. At a quarter turn the tangent is infinite, and both
// clamp it.
Matrix SkewX(Angle angle, bool& clamped) noexcept;
Matrix SkewY(Angle angle, bool& clamped) noexcept;

}  // namespace bn::draw
