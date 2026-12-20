#include "draw/svg_number.h"

#include <array>

namespace bn::draw {

namespace {

// The largest value a Number may have: 2^30, in 1/2^32ths.
constexpr std::uint64_t kLargest = 4611686018427387904;

// The largest value the part before the point may have: 2^30.
constexpr std::uint64_t kLargestWhole = 1073741824;

// Bound both counts so their sum and difference fit a signed 32-bit integer.
constexpr std::int32_t kMostPlaces = 1'000'000'000;

// The value of a 1 in each place after the point, in 1/2^48ths: a tenth, a
// hundredth and so on. Twelve places are more than a Number can resolve.
constexpr std::array<std::uint64_t, 12> kPlaces = {28147497671066, 2814749767107, 281474976711, 28147497671,
                                                   2814749767,     281474977,     28147498,     2814750,
                                                   281475,         28147,         2815,         281};

}  // namespace

bool SvgNumber::TakeExponentMark(char c) noexcept {
  if (c == 'e' || c == 'E') {
    stage_ = Stage::kExponentMark;
    return true;
  }
  return false;
}

bool SvgNumber::Take(char c) noexcept {
  const bool digit = core::IsAsciiDigit(c);
  const auto value = static_cast<std::uint8_t>(digit ? c - '0' : 0);
  const auto addDigit = [this, value](bool afterPoint) noexcept {
    if (kept_ == 0 && value == 0) {
      if (afterPoint && point_ > -kMostPlaces) {
        --point_;
      }
      return;
    }
    if (kept_ < digits_.size()) {
      digits_[kept_] = value;
      ++kept_;
    }
    if (!afterPoint && point_ < kMostPlaces) {
      ++point_;
    }
  };
  const auto addExponent = [this, value]() noexcept {
    exponent_ = exponent_ < kMostPlaces / 10 ? (exponent_ * 10) + value : kMostPlaces;
  };

  switch (stage_) {
    case Stage::kStart:
      if (c == '+' || c == '-') {
        negative_ = c == '-';
        stage_ = Stage::kSign;
        return true;
      }
      [[fallthrough]];
    case Stage::kSign:
      if (digit) {
        addDigit(false);
        stage_ = Stage::kWhole;
        return true;
      }
      if (c == '.') {
        stage_ = Stage::kLonePoint;
        return true;
      }
      return false;
    case Stage::kWhole:
      if (digit) {
        addDigit(false);
        return true;
      }
      if (c == '.') {
        stage_ = Stage::kPoint;
        return true;
      }
      return TakeExponentMark(c);
    case Stage::kPoint:
    case Stage::kFraction:
      if (digit) {
        addDigit(true);
        stage_ = Stage::kFraction;
        return true;
      }
      return TakeExponentMark(c);
    case Stage::kLonePoint:
      if (digit) {
        addDigit(true);
        stage_ = Stage::kFraction;
        return true;
      }
      return false;
    case Stage::kExponentMark:
      if (c == '+' || c == '-') {
        exponentNegative_ = c == '-';
        stage_ = Stage::kExponentSign;
        return true;
      }
      [[fallthrough]];
    case Stage::kExponentSign:
    case Stage::kExponent:
      if (digit) {
        addExponent();
        stage_ = Stage::kExponent;
        return true;
      }
      return false;
  }
  return false;
}

bool SvgNumber::Valid() const noexcept {
  return stage_ == Stage::kWhole || stage_ == Stage::kPoint || stage_ == Stage::kFraction || stage_ == Stage::kExponent;
}

Number SvgNumber::Value(bool& clamped) const noexcept {
  if (kept_ == 0) {
    return 0;
  }
  // Move the point while the digits are still decimal. The whole part has
  // at most ten places in range, and digits_ supplies zeros past the last
  // digit written. A point before the first digit leaves leading zeros in
  // the fraction.
  const std::int32_t point = point_ + (exponentNegative_ ? -exponent_ : exponent_);
  if (point > 10) {
    clamped = true;
    return negative_ ? -static_cast<Number>(kLargest) : static_cast<Number>(kLargest);
  }
  std::size_t at = 0;
  std::uint64_t whole = 0;
  if (point > 0) {
    for (; at < static_cast<std::size_t>(point); ++at) {
      whole = (whole * 10) + digits_[at];
    }
  }
  std::uint64_t fraction = 0;
  std::size_t place = point < 0 ? static_cast<std::size_t>(-point) : 0;
  for (; at < kept_ && place < kPlaces.size(); ++at, ++place) {
    fraction += digits_[at] * kPlaces[place];
  }
  constexpr std::uint64_t kHalf = 32768;
  std::uint64_t size = kLargest;
  if (whole <= kLargestWhole) {
    size = (whole << 32U) + ((fraction + kHalf) >> 16U);
  }
  if (whole > kLargestWhole || size > kLargest) {
    size = kLargest;
    clamped = true;
  }
  const auto number = static_cast<Number>(size);
  return negative_ ? -number : number;
}

Fixed FixedOf(Number number, bool& clamped) noexcept {
  constexpr int kShift = 32 - kFixedBits;
  constexpr Number kHalf = 524288;
  return Clamp32(ShiftDown(number + kHalf, kShift), clamped);
}

Coefficient CoefficientOf(Number number, bool& clamped) noexcept {
  constexpr int kShift = 32 - kCoefficientBits;
  constexpr Number kHalf = 2048;
  return Clamp32(ShiftDown(number + kHalf, kShift), clamped);
}

Angle AngleOfDegrees(Number number) noexcept {
  // A full turn is 360 degrees, or 2^32 in an Angle, and the number is in
  // 1/2^32ths of a degree. So the angle is the number divided by 360, and
  // whatever does not fit in 32 bits is whole turns.
  return static_cast<Angle>(static_cast<std::uint64_t>(number / 360));
}

bool ScanNumber(std::string_view text, std::size_t& at, Number& number, bool& clamped) noexcept {
  SvgNumber reader;
  std::size_t end = at;
  while (end < text.size() && reader.Take(text[end])) {
    ++end;
  }
  if (!reader.Valid()) {
    return false;
  }
  number = reader.Value(clamped);
  at = end;
  return true;
}

}  // namespace bn::draw
