#include "draw/fill.h"

#include <algorithm>

namespace bn::draw {

namespace {

// The filler places lines to a 256th of a pixel, and the count for a pixel that
// a shape covers wholly, going around it once, is 256.
constexpr int kStepBits = 8;
constexpr unsigned kStepShift = 8;  // The same, for shifting an unsigned number.
constexpr std::int32_t kPixel = 256;

// How far `top` may be from the picture's first row.
constexpr std::int32_t kFurthestTop = 1048576;

// `over` divided by `under`, which is positive, rounded down. Most numbers
// divided here are small, and the device divides 32-bit numbers far more
// quickly than 64-bit ones.
std::int64_t Floored(std::int64_t over, std::int64_t under) noexcept {
  if (under <= 0) {
    return 0;  // No caller here divides by such a number, and none could.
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

// The row a height is in.
std::int32_t RowOf(std::int32_t y) noexcept { return ShiftDown(y, kStepBits); }

// How much of a pixel is covered, out of 256, where the outline has gone around
// it `winding` 256ths of a time.
std::uint32_t Covered(std::int32_t winding, FillRule rule) noexcept {
  const auto size = static_cast<std::uint32_t>(winding < 0 ? -winding : winding);
  if (rule == FillRule::kNonZero) {
    return std::min<std::uint32_t>(size, kPixel);
  }
  // Around once is inside, around twice is outside again, and so on: the count
  // folds back on itself at each whole number.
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
  std::fill(cells_.begin(), cells_.end(), std::int16_t{0});
  // After the cells, for each row: the first and the last cell in use. A first
  // after the last means that the row has none.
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
  // Anything to the right of the strip changes nothing in it. Anything to the
  // left of it covers every pixel of its row, as if it were in the first pixel.
  if (amount == 0 || pixel >= width_) {
    return;
  }
  pixel = std::max<std::int32_t>(pixel, 0);
  const auto wide = static_cast<std::size_t>(width_);
  const auto at = static_cast<std::size_t>(row);
  std::int16_t& cell = cells_[(at * wide) + static_cast<std::size_t>(pixel)];
  // Cells wrap around rather than overflow: see the limit in fill.h.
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
  // Orient the line from its upper end to its lower end, with `sign` recording
  // the direction it actually ran.
  std::int32_t sign = 1;
  if (from.y > to.y) {
    std::swap(from, to);
    sign = -1;
  }
  if (to.y <= top_ || from.y >= bottom_) {
    return;
  }

  // Keep one pixel on either side of the strip, and cut off what lies beyond:
  // on the left, it counts only through its vertical extent, and on the right,
  // not at all. The points where the line crosses those two edges are computed
  // from the whole line, so they are the same whichever strip is being drawn.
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
  // The height at which the line reaches `x`. It crosses an edge only if it is
  // not vertical, so `dx` is not 0 here.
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
  // The line's x at a height: always computed from its two ends, never from
  // where the previous row left off, so that every strip finds it in the same
  // place.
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

// Adds a slice of a line to its row. Every pixel to the right of the line gains
// the slice's height, every pixel to the left of it gains nothing, and a pixel
// that the line passes through gains the part of the height that lies to the
// right of the line within it.
//
// Cells hold differences: a cell holds what its pixel gains beyond what the
// previous pixel gained. So a slice adds to the cells of the pixels it passes
// through and of the pixel after them, and what it adds to them sums to its
// height exactly, however the parts are rounded. That keeps a shape's coverage
// from leaking along the row past its far edge.
void Filler::AddSlice(std::int32_t row, std::int32_t x0, std::int32_t x1, std::int32_t height) noexcept {
  if (height == 0) {
    return;
  }
  const std::int32_t nearer = std::min(x0, x1);
  const std::int32_t further = std::max(x0, x1);
  const std::int32_t first = ShiftDown(nearer, kStepBits);
  const std::int32_t firstEdge = first * kPixel;
  if (further <= firstEdge + kPixel) {
    // All within one pixel. The pixel gains the height minus the share that
    // lies left of the line, which depends on the middle of the slice; and the
    // pixel after it gains the rest.
    const std::int32_t middle = (x0 + x1) - (2 * firstEdge);
    const std::int32_t rest = ShiftDown((height * middle) + kPixel, kStepBits + 1);
    Add(row, first, height - rest);
    Add(row, first + 1, rest);
    return;
  }

  // Across several pixels. The loop computes what each pixel has gained once
  // the line has passed it, one pixel at a time, rounds it, and adds to each
  // cell the difference between its pixel and the previous one.
  const std::int32_t sign = height < 0 ? -1 : 1;
  const auto size = static_cast<std::uint32_t>(height < 0 ? -height : height);
  const auto span = static_cast<std::uint32_t>(further - nearer);
  // What each whole pixel of the line's horizontal extent adds, in 16,384ths.
  constexpr unsigned kFiner = 14;
  constexpr std::uint64_t kHalf = 8192;
  const std::uint64_t perPixel = (size << (kFiner + kStepShift)) / span;
  const std::int32_t last = ShiftDown(further - 1, kStepBits);
  const auto inFirst = static_cast<std::uint64_t>(firstEdge + kPixel - nearer);
  const auto inLast = static_cast<std::uint64_t>(further - (last * kPixel));
  const std::uint64_t whole = std::uint64_t{size} << kFiner;

  // The line cuts a triangular corner off the first pixel and off the last;
  // between them, the gain rises by the same amount per pixel.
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
    // Two stops at the same offset make a step, with no segment between them.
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
      // Alternating directions: the pattern repeats every two ramp lengths, and
      // runs backwards in the second half.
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
  // The first stop beyond the position: the position lies between it and the
  // previous stop. At a step, a position at the step's offset counts as past
  // both of its stops.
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
  // Opacity out of 256, so that full opacity leaves nothing underneath showing.
  const auto outOf256 = [](std::uint32_t solid) noexcept { return solid + (solid >> 7U); };
  const std::uint32_t strength = outOf256(opacity);
  // Each pixel's position along a ramp: clamped so that no sum below can
  // overflow, whatever the ramp holds.
  const std::int64_t rampAt = ramp == nullptr ? 0 : std::clamp(ramp->at, -GrayRamp::kFurthest, GrayRamp::kFurthest);
  const std::int64_t rampAcross =
      ramp == nullptr ? 0 : std::clamp(ramp->across, -GrayRamp::kMostStep, GrayRamp::kMostStep);
  const std::int64_t rampDown = ramp == nullptr ? 0 : std::clamp(ramp->down, -GrayRamp::kMostStep, GrayRamp::kMostStep);
  const auto wide = static_cast<std::size_t>(width_);
  const std::size_t extents = wide * static_cast<std::size_t>(rows_);
  const bool boxed = from != nullptr && to != nullptr;
  // How much of the pixel, or of the row, that begins at `start` lies
  // between two edges of the box, in 256ths.
  const auto share = [](std::int64_t start, std::int32_t low, std::int32_t high) noexcept {
    const std::int64_t inside = std::min<std::int64_t>(start + kPixel, high) - std::max<std::int64_t>(start, low);
    return static_cast<std::uint32_t>(std::clamp<std::int64_t>(inside, 0, kPixel));
  };
  // The pixels that lie wholly inside the box horizontally: from the first
  // whose left edge is not left of the box's left edge, up to the one whose
  // right edge is past the box's right edge. For those pixels, in a row that
  // lies wholly inside the box vertically, the box changes nothing, and the
  // loop computes nothing for it.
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
    // Along the row, the cells sum to how many times the outline has gone
    // around each pixel. Past the last cell in use, the sum stops changing: the
    // row is done unless the shape continues to the strip's edge.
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
        // Only the part of it that is inside the box, horizontally and
        // vertically.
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
