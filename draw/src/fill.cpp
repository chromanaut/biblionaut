#include "draw/fill.h"

#include <algorithm>

namespace bn::draw {

namespace {

// The filler rounds points to a 256th of a pixel. It counts 256 for a whole
// pixel that an outline goes around once.
constexpr int kStepBits = 8;
constexpr unsigned kStepShift = 8;  // kStepBits for shifting an unsigned number.
constexpr std::int32_t kPixel = 256;

// The largest distance of `top` from the picture's first row.
constexpr std::int32_t kFurthestTop = 1048576;

// Returns `over` divided by `under`, which must be positive, rounded down. Most
// of these numbers are small, and the device divides 32-bit numbers far more
// quickly than 64-bit ones.
std::int64_t Floored(std::int64_t over, std::int64_t under) noexcept {
  if (under <= 0) {
    return 0;  // No caller passes such a divisor.
  }
  if (over >= INT32_MIN && over <= INT32_MAX && under <= INT32_MAX) {
    const auto small = static_cast<std::int32_t>(over);
    const auto by = static_cast<std::int32_t>(under);
    const std::int32_t quotient = small / by;
    return small % by < 0 ? quotient - 1 : quotient;
  }
  const std::int64_t quotient = over / under;
  return over % under < 0 ? quotient - 1 : quotient;
}

// Returns the row that contains the height `y`.
std::int32_t RowOf(std::int32_t y) noexcept { return ShiftDown(y, kStepBits); }

// Returns how much of a pixel the shape covers, out of 256, for a winding
// number in 256ths.
std::uint32_t Covered(std::int32_t winding, FillRule rule) noexcept {
  const auto size = static_cast<std::uint32_t>(winding < 0 ? -winding : winding);
  if (rule == FillRule::kNonZero) {
    return std::min<std::uint32_t>(size, kPixel);
  }
  // An odd winding number is inside and an even one is outside, so the coverage
  // rises to each odd number and falls to each even one.
  const std::uint32_t folded = size & 511U;
  return folded <= kPixel ? folded : 512U - folded;
}

}  // namespace

bool Filler::Begin(std::span<std::uint8_t> gray, std::size_t width, std::int32_t top,
                   std::span<std::int16_t> cells) noexcept {
  rows_ = 0;
  if (width == 0 || width > kMostWidth || gray.empty() || gray.size() % width != 0) {
    return false;
  }
  const std::size_t rows = gray.size() / width;
  if (rows > kMostRows || top > kFurthestTop || top < -kFurthestTop || cells.size() < CellsFor(width, rows)) {
    return false;
  }
  gray_ = gray;
  cells_ = cells.first(CellsFor(width, rows));
  width_ = static_cast<std::int32_t>(width);
  rows_ = static_cast<std::int32_t>(rows);
  top_ = top * kPixel;
  bottom_ = top_ + (rows_ * kPixel);
  firstRow_ = rows_;
  lastRow_ = -1;
  start_ = {};
  current_ = {};
  cellsTouched_ = 0;
  pixelsVisited_ = 0;
  std::ranges::fill(cells_, std::int16_t{0});
  // The cells after the pixels' hold the first and the last used cell of each
  // row. A first cell after the last means that the row has none.
  const std::size_t extents = width * rows;
  for (std::size_t row = 0; row < rows; ++row) {
    cells_[extents + (2 * row)] = static_cast<std::int16_t>(width_);
    cells_[extents + (2 * row) + 1] = -1;
  }
  return true;
}

Filler::Place Filler::PlaceOf(Point point) noexcept {
  constexpr int kShift = kFixedBits - kStepBits;
  constexpr std::int64_t kHalf = 8;
  return {.x = static_cast<std::int32_t>(ShiftDown(std::int64_t{point.x} + kHalf, kShift)),
          .y = static_cast<std::int32_t>(ShiftDown(std::int64_t{point.y} + kHalf, kShift))};
}

void Filler::MoveTo(Point to) noexcept {
  CloseOutline();
  start_ = PlaceOf(to);
  current_ = start_;
}

void Filler::LineTo(Point to) noexcept {
  const Place place = PlaceOf(to);
  AddLine(current_, place);
  current_ = place;
}

void Filler::Close() noexcept { CloseOutline(); }

void Filler::CloseOutline() noexcept {
  if (current_ != start_) {
    AddLine(current_, start_);
    current_ = start_;
  }
}

void Filler::Add(std::int32_t row, std::int32_t pixel, std::int32_t amount) noexcept {
  // A line to the right of the strip changes nothing in it. A line to the left
  // counts for every pixel of the row, so it goes into the first pixel's cell.
  if (amount == 0 || pixel >= width_) {
    return;
  }
  pixel = std::max<std::int32_t>(pixel, 0);
  const auto wide = static_cast<std::size_t>(width_);
  const auto at = static_cast<std::size_t>(row);
  std::int16_t& cell = cells_[(at * wide) + static_cast<std::size_t>(pixel)];
  // The unsigned addition makes a cell wrap (the comment on Filler describes
  // the effect).
  cell = static_cast<std::int16_t>(
      static_cast<std::uint16_t>(static_cast<std::uint16_t>(cell) + static_cast<std::uint16_t>(amount)));
  const std::size_t extents = (wide * static_cast<std::size_t>(rows_)) + (2 * at);
  cells_[extents] = std::min(cells_[extents], static_cast<std::int16_t>(pixel));
  cells_[extents + 1] = std::max(cells_[extents + 1], static_cast<std::int16_t>(pixel));
  firstRow_ = std::min(firstRow_, row);
  lastRow_ = std::max(lastRow_, row);
  ++cellsTouched_;
}

void Filler::AddLine(Place from, Place to) noexcept {
  if (rows_ == 0 || from.y == to.y) {
    return;
  }
  // Orient the line downward. `sign` records the line's own direction.
  std::int32_t sign = 1;
  if (from.y > to.y) {
    std::swap(from, to);
    sign = -1;
  }
  if (to.y <= top_ || from.y >= bottom_) {
    return;
  }

  // Cut the line one pixel outside the strip on either side. To the left of the
  // strip, only the line's vertical extent counts, and to the right, nothing
  // does. Compute the crossings from the whole line, so that they are the same
  // in every strip.
  const std::int32_t left = -kPixel;
  const std::int32_t right = (width_ + 1) * kPixel;
  if (from.x <= left && to.x <= left) {
    AddBeside(from.y, to.y, sign);
    return;
  }
  if (from.x >= right && to.x >= right) {
    return;
  }
  const std::int64_t dx = std::int64_t{to.x} - from.x;
  const std::int64_t dy = std::int64_t{to.y} - from.y;
  // Returns the height at which the line reaches `x`. Only a line that is not
  // vertical crosses an edge, so `dx` is not 0 here.
  const auto heightAt = [&from, &to, dx, dy](std::int32_t x) noexcept {
    const std::int64_t along = (std::int64_t{x} - from.x) * dy;
    const std::int64_t y = from.y + (dx > 0 ? Floored(along, dx) : Floored(-along, -dx));
    return static_cast<std::int32_t>(std::clamp<std::int64_t>(y, from.y, to.y));
  };

  Place upper = from;
  if (from.x < left) {
    upper = {.x = left, .y = heightAt(left)};
    AddBeside(from.y, upper.y, sign);
  } else if (from.x > right) {
    upper = {.x = right, .y = heightAt(right)};
  }
  Place lower = to;
  if (to.x < left) {
    lower = {.x = left, .y = heightAt(left)};
    AddBeside(lower.y, to.y, sign);
  } else if (to.x > right) {
    lower = {.x = right, .y = heightAt(right)};
  }
  if (upper.y < lower.y) {
    AddAcross(upper.x, upper.y, lower.x, lower.y, sign);
  }
}

void Filler::AddBeside(std::int32_t top, std::int32_t bottom, std::int32_t sign) noexcept {
  top = std::max(top, top_);
  bottom = std::min(bottom, bottom_);
  while (top < bottom) {
    const std::int32_t rowEnd = (RowOf(top) + 1) * kPixel;
    const std::int32_t next = std::min(rowEnd, bottom);
    Add(RowOf(top - top_), 0, sign * (next - top));
    top = next;
  }
}

void Filler::AddAcross(std::int32_t x0, std::int32_t y0, std::int32_t x1, std::int32_t y1, std::int32_t sign) noexcept {
  const std::int64_t dx = std::int64_t{x1} - x0;
  const std::int64_t dy = std::int64_t{y1} - y0;
  // Returns the line's x at a height. It computes x from the line's two ends,
  // never from the previous row, so that every strip gets the same x.
  const auto acrossAt = [x0, y0, x1, y1, dx, dy](std::int32_t y) noexcept {
    if (y == y0) {
      return x0;
    }
    if (y == y1) {
      return x1;
    }
    return static_cast<std::int32_t>(x0 + Floored(dx * (std::int64_t{y} - y0), dy));
  };

  std::int32_t y = std::max(y0, top_);
  const std::int32_t end = std::min(y1, bottom_);
  if (y >= end) {
    return;
  }
  std::int32_t x = acrossAt(y);
  while (y < end) {
    const std::int32_t rowEnd = (RowOf(y) + 1) * kPixel;
    const std::int32_t next = std::min(rowEnd, end);
    const std::int32_t nextX = acrossAt(next);
    AddSlice(RowOf(y - top_), x, nextX, sign * (next - y));
    x = nextX;
    y = next;
  }
}

// Adds a slice of a line to its row. Each pixel to the right of the line gains
// the slice's height, and each pixel to the left gains nothing. A pixel that
// the line crosses gains the height times the fraction of the pixel to the
// right of the line.
//
// A cell holds the difference between its pixel's gain and the previous
// pixel's. So a slice adds only to the cells of the pixels that it crosses and
// to the next cell. Those amounts must add up to exactly the slice's height,
// despite the rounding. Otherwise a shape's coverage would leak along the row
// past its far edge.
void Filler::AddSlice(std::int32_t row, std::int32_t x0, std::int32_t x1, std::int32_t height) noexcept {
  if (height == 0) {
    return;
  }
  const std::int32_t nearer = std::min(x0, x1);
  const std::int32_t further = std::max(x0, x1);
  const std::int32_t first = ShiftDown(nearer, kStepBits);
  const std::int32_t firstEdge = first * kPixel;
  if (further <= firstEdge + kPixel) {
    // The slice is within one pixel. The mean x of the slice gives the fraction
    // of the pixel to the left of the line. Add that fraction of the height to
    // the next pixel's cell, and the rest to this pixel's cell.
    const std::int32_t middle = (x0 + x1) - (2 * firstEdge);
    const std::int32_t rest = ShiftDown((height * middle) + kPixel, kStepBits + 1);
    Add(row, first, height - rest);
    Add(row, first + 1, rest);
    return;
  }

  // The slice crosses several pixels. The loop computes and rounds each pixel's
  // gain, and adds the difference from the previous pixel's gain to the cell.
  const std::int32_t sign = height < 0 ? -1 : 1;
  const auto size = static_cast<std::uint32_t>(height < 0 ? -height : height);
  const auto span = static_cast<std::uint32_t>(further - nearer);
  // The gain per whole pixel of the line's horizontal extent, in 16,384ths.
  constexpr unsigned kFiner = 14;
  constexpr std::uint64_t kHalf = 8192;
  const std::uint64_t perPixel = (size << (kFiner + kStepShift)) / span;
  const std::int32_t last = ShiftDown(further - 1, kStepBits);
  const auto inFirst = static_cast<std::uint64_t>(firstEdge + kPixel - nearer);
  const auto inLast = static_cast<std::uint64_t>(further - (last * kPixel));
  const std::uint64_t whole = std::uint64_t{size} << kFiner;

  // The line cuts a triangle off the first pixel and off the last. Between
  // them, the gain rises by the same amount per pixel.
  constexpr unsigned kHalfOfSquare = 1 + (2 * kStepShift);
  std::uint64_t gained = (perPixel * inFirst * inFirst) >> kHalfOfSquare;
  std::int32_t given = 0;
  for (std::int32_t pixel = first; pixel <= last; ++pixel) {
    if (pixel == last) {
      gained = whole - ((perPixel * inLast * inLast) >> kHalfOfSquare);
    } else if (pixel == first + 1) {
      gained = (perPixel * (inFirst + (kPixel / 2))) >> kStepShift;
    } else if (pixel > first) {
      gained += perPixel;
    }
    const auto rounded = static_cast<std::int32_t>((gained + kHalf) >> kFiner);
    Add(row, pixel, sign * (rounded - given));
    given = rounded;
  }
  Add(row, last + 1, sign * (static_cast<std::int32_t>(size) - given));
}

void GrayRamp::Begin() noexcept {
  stops = std::min(stops, kMostStops);
  constexpr std::int64_t kRateOne = 16777216;  // A rate is in 2^24ths.
  for (std::size_t stop = 1; stop < stops; ++stop) {
    offsets[stop] = std::max(offsets[stop], offsets[stop - 1]);
    const std::int64_t length = std::int64_t{offsets[stop]} - offsets[stop - 1];
    grayRates_[stop] = length == 0 ? 0 : ((std::int64_t{grays[stop]} - grays[stop - 1]) * kRateOne) / length;
    alphaRates_[stop] = length == 0 ? 0 : ((std::int64_t{alphas[stop]} - alphas[stop - 1]) * kRateOne) / length;
  }
}

void GrayRamp::At(std::int64_t along, std::uint8_t& gray, std::uint8_t& alpha) const noexcept {
  if (stops == 0) {
    gray = 0;
    alpha = 0;
    return;
  }
  switch (spread) {
    case Spread::kPad:
      along = std::clamp<std::int64_t>(along, 0, kOne);
      break;
    case Spread::kReflect: {
      // The pattern repeats every two lengths of the ramp, and runs backward
      // in the second.
      constexpr std::int64_t kTwice = 2 * kOne;
      along = ((along % kTwice) + kTwice) % kTwice;
      if (along > kOne) {
        along = kTwice - along;
      }
      break;
    }
    case Spread::kRepeat:
      along = ((along % kOne) + kOne) % kOne;
      break;
  }
  // Find the first stop beyond the position. At a step, a position at the
  // step's offset is past both of its stops.
  std::size_t after = 0;
  while (after < stops && offsets[after] <= along) {
    ++after;
  }
  if (after == 0 || after == stops) {
    const std::size_t stop = after == 0 ? 0 : stops - 1;
    gray = grays[stop];
    alpha = alphas[stop];
    return;
  }
  constexpr std::int64_t kHalf = 8388608;
  const std::int64_t into = along - offsets[after - 1];
  gray = static_cast<std::uint8_t>(
      std::clamp<std::int64_t>(grays[after - 1] + ShiftDown((into * grayRates_[after]) + kHalf, 24), 0, 255));
  alpha = static_cast<std::uint8_t>(
      std::clamp<std::int64_t>(alphas[after - 1] + ShiftDown((into * alphaRates_[after]) + kHalf, 24), 0, 255));
}

void Filler::Fill(FillRule rule, std::uint8_t gray, std::uint8_t opacity) noexcept {
  FillWithin(rule, gray, nullptr, opacity, nullptr, nullptr);
}

void Filler::Fill(FillRule rule, std::uint8_t gray, std::uint8_t opacity, Point from, Point to) noexcept {
  const Place first = PlaceOf(from);
  const Place last = PlaceOf(to);
  FillWithin(rule, gray, nullptr, opacity, &first, &last);
}

void Filler::Fill(FillRule rule, const GrayRamp& ramp, std::uint8_t opacity) noexcept {
  FillWithin(rule, 0, &ramp, opacity, nullptr, nullptr);
}

void Filler::Fill(FillRule rule, const GrayRamp& ramp, std::uint8_t opacity, Point from, Point to) noexcept {
  const Place first = PlaceOf(from);
  const Place last = PlaceOf(to);
  FillWithin(rule, 0, &ramp, opacity, &first, &last);
}

void Filler::FillWithin(FillRule rule, std::uint8_t gray, const GrayRamp* ramp, std::uint8_t opacity, const Place* from,
                        const Place* to) noexcept {
  CloseOutline();
  // Converts an opacity from the range 0 to 255 to the range 0 to 256, so that
  // a fully opaque shape hides what is underneath.
  const auto outOf256 = [](std::uint32_t solid) noexcept { return solid + (solid >> 7U); };
  const std::uint32_t strength = outOf256(opacity);
  // Clamp the ramp's numbers, so that no sum below can overflow.
  const std::int64_t rampAt = ramp == nullptr ? 0 : std::clamp(ramp->at, -GrayRamp::kFurthest, GrayRamp::kFurthest);
  const std::int64_t rampAcross =
      ramp == nullptr ? 0 : std::clamp(ramp->across, -GrayRamp::kMostStep, GrayRamp::kMostStep);
  const std::int64_t rampDown = ramp == nullptr ? 0 : std::clamp(ramp->down, -GrayRamp::kMostStep, GrayRamp::kMostStep);
  const auto wide = static_cast<std::size_t>(width_);
  const std::size_t extents = wide * static_cast<std::size_t>(rows_);
  const bool boxed = from != nullptr && to != nullptr;
  // Returns how much of the pixel or the row that begins at `start` is between
  // two edges of the box, in 256ths.
  const auto share = [](std::int64_t start, std::int32_t low, std::int32_t high) noexcept {
    const std::int64_t inside = std::min<std::int64_t>(start + kPixel, high) - std::max<std::int64_t>(start, low);
    return static_cast<std::uint32_t>(std::clamp<std::int64_t>(inside, 0, kPixel));
  };
  // The pixels that are wholly inside the box horizontally. If the row is also
  // wholly inside vertically, the box does not change these pixels, and the
  // loop skips the box's arithmetic.
  const std::int64_t wholeFrom = boxed ? ShiftDown(std::int64_t{from->x} + (kPixel - 1), kStepBits) : 0;
  const std::int64_t wholeTo = boxed ? ShiftDown(std::int64_t{to->x}, kStepBits) : 0;
  for (std::int32_t row = firstRow_; row <= lastRow_; ++row) {
    const auto at = static_cast<std::size_t>(row);
    const std::uint32_t rowShare = boxed ? share(std::int64_t{top_} + (std::int64_t{row} * kPixel), from->y, to->y)
                                         : static_cast<std::uint32_t>(kPixel);
    const bool wholeRow = rowShare == static_cast<std::uint32_t>(kPixel);
    const std::int32_t first = cells_[extents + (2 * at)];
    const std::int32_t last = cells_[extents + (2 * at) + 1];
    cells_[extents + (2 * at)] = static_cast<std::int16_t>(width_);
    cells_[extents + (2 * at) + 1] = -1;
    // The running sum of the cells is each pixel's winding number, in 256ths.
    // After the last used cell the sum stays the same, so the row ends there
    // unless the sum is not 0.
    std::uint16_t sum = 0;
    for (std::int32_t pixel = first; pixel < width_; ++pixel) {
      const std::size_t index = (at * wide) + static_cast<std::size_t>(pixel);
      if (pixel <= last) {
        sum = static_cast<std::uint16_t>(sum + static_cast<std::uint16_t>(cells_[index]));
        cells_[index] = 0;
      } else if (sum == 0) {
        break;
      }
      ++pixelsVisited_;
      std::uint8_t pixelGray = gray;
      std::uint32_t pixelStrength = strength;
      if (ramp != nullptr) {
        std::uint8_t solid = 0;
        ramp->At(rampAt + (rampDown * (std::int64_t{top_ / kPixel} + row)) + (rampAcross * pixel), pixelGray, solid);
        pixelStrength = outOf256(((std::uint32_t{opacity} * solid) + 127U) / 255U);
      }
      std::uint32_t cover = Covered(static_cast<std::int16_t>(sum), rule) * pixelStrength;
      const bool wholePixel = wholeRow && pixel >= wholeFrom && pixel < wholeTo;
      if (boxed && cover != 0 && !wholePixel) {
        // Reduce the coverage to the part of the pixel inside the box.
        const std::uint32_t inside = ((share(std::int64_t{pixel} * kPixel, from->x, to->x) * rowShare) + 128U) >> 8U;
        cover = ((cover * inside) + 128U) >> 8U;
      }
      if (cover != 0) {
        std::uint8_t& under = gray_[index];
        constexpr std::int32_t kHalf = 32768;
        const std::int32_t change = (std::int32_t{pixelGray} - under) * static_cast<std::int32_t>(cover);
        under = static_cast<std::uint8_t>(under + ShiftDown(change + kHalf, 16));
      }
    }
  }
  firstRow_ = rows_;
  lastRow_ = -1;
}

}  // namespace bn::draw
