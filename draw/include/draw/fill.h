#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "draw/fixed.h"
#include "draw/flatten.h"

namespace bn::draw {

// Which parts of an outline that crosses itself, or that has other outlines
// within it, are inside.
enum class FillRule : std::uint8_t {
  kNonZero,  // Wherever the outline goes around more times one way than the other.
  kEvenOdd,  // Wherever a line out to the edge would cross the outline an odd number of times.
};

// A gray that changes along one direction across the picture, as a linear
// gradient does. A pixel's gray depends on where the pixel's center lies along
// the ramp.
struct GrayRamp {
  // Positions along the ramp are in kOne-ths: 0 at its start, kOne at its end.
  static constexpr std::int64_t kOne = 16777216;
  // The largest step across or down, and the furthest along that the first
  // pixel may be. The filler clamps larger values to these.
  static constexpr std::int64_t kMostStep = 1099511627776;
  static constexpr std::int64_t kFurthest = 1152921504606846976;

  // What lies beyond either end: the gray at that end; the ramp repeated in
  // alternating directions; or the ramp repeated from its start.
  enum class Spread : std::uint8_t { kPad, kReflect, kRepeat };

  // How far along the ramp the center of the picture's top left pixel is, and
  // how much further along each pixel to the right is, and each pixel down.
  std::int64_t at = 0;
  std::int64_t across = 0;
  std::int64_t down = 0;

  // Its stops: the offset of each along the ramp, from 0 to kOne and none
  // before the previous stop, and the gray and alpha at each. Between two
  // stops, the gray changes linearly from one to the other, and two stops at
  // the same offset make a step. Before the first stop and after the last, the
  // gray and alpha are that stop's.
  static constexpr std::size_t kMostStops = 8;
  std::array<std::int32_t, kMostStops> offsets{};
  std::size_t stops = 0;
  std::array<std::uint8_t, kMostStops> grays{};
  std::array<std::uint8_t, kMostStops> alphas{};
  Spread spread = Spread::kPad;

  // Computes how fast each segment of the ramp changes, once its stops are set.
  void Begin() noexcept;
  // The gray and alpha at position `along`, with what lies beyond the ends
  // determined by `spread`. Black and transparent if there are no stops.
  void At(std::int64_t along, std::uint8_t& gray, std::uint8_t& alpha) const noexcept;

 private:
  // For each segment, from one stop to the next: how much gray and how much
  // alpha each kOne-th along adds, in 2^24ths.
  std::array<std::int64_t, kMostStops> grayRates_{};
  std::array<std::int64_t, kMostStops> alphaRates_{};
};

// What a renderer draws a drawing into: the lines of each shape's outline, in
// the picture's pixels, and then the shape's filling, which consumes the lines
// passed since the previous filling. A Filler draws them into a strip of the
// picture as they arrive; a SpoolWriter (draw/spool.h) records them, to draw
// into each strip later. Width(), Top() and Rows() return the part of the
// picture that the caller needs, so that the flattener need not divide finely
// what lies outside it.
class Canvas : public LineSink {
 public:
  virtual void Fill(FillRule rule, std::uint8_t gray, std::uint8_t opacity) noexcept = 0;
  virtual void Fill(FillRule rule, std::uint8_t gray, std::uint8_t opacity, Point from, Point to) noexcept = 0;
  virtual void Fill(FillRule rule, const GrayRamp& ramp, std::uint8_t opacity) noexcept = 0;
  virtual void Fill(FillRule rule, const GrayRamp& ramp, std::uint8_t opacity, Point from, Point to) noexcept = 0;
  virtual std::int32_t Width() const noexcept = 0;
  virtual std::int32_t Top() const noexcept = 0;
  virtual std::int32_t Rows() const noexcept = 0;

 protected:
  ~Canvas() = default;  // Never destroyed through the interface.
};

// Fills outlines with a gray, one strip of a picture at a time.
//
// It is a LineSink, so a PathFlattener can pass its lines to it. The caller
// passes it the lines of one shape, and then Fill() lays the shape over the
// strip, over whatever the strip already holds, so that one shape can lie on
// top of another. Edges are antialiased: a pixel that the outline passes
// through receives as much of the gray as the shape covers of it, computed from
// the outline itself and not by sampling points.
//
// It stores none of an outline. As each line arrives, the filler adds what the
// line adds to or subtracts from each pixel's coverage into a cell for that
// pixel, and then forgets the line. So the strip determines the memory that it
// needs, two bytes per pixel and four per row, not the drawing: an outline of a
// hundred thousand lines needs no more than one of three. The caller draws a
// picture taller than the available memory as several strips, and renders the
// drawing once for each strip. The picture comes out the same however it is
// divided into strips.
//
// Lines may lie anywhere. The filler skips a line above or below the strip, a
// line to the right of it changes nothing, and a line to the left of it
// contributes only through its vertical extent.
//
// No line can make a call slow, either: wherever a line runs, it adds to no
// more cells than MostCellsPerLine(), and Fill() examines each pixel of the
// strip at most once.
//
// Two limits.
//
// A cell holds how much of its pixel the outline has gone around, counted once
// for each time around, and not which parts of the pixel those were. That is
// exact wherever the count is the same over the whole pixel except for one
// step, which is the case for every pixel with one edge of a shape through it,
// or a corner, or the edge between two overlapping parts. It is inexact only
// near where the outline crosses itself inside the pixel, or runs twice along
// the same edge: there the filler counts the parts as if they lay side by side.
// A shape drawn twice in one outline comes out with a heavier edge by kNonZero,
// and by kEvenOdd, where it should not show at all, with a line a pixel wide
// where its edge was.
//
// And an outline that goes around a pixel more than 127 times in the same
// direction exceeds what a cell can count. Filled by kEvenOdd, it still comes
// out correct; by kNonZero, it can come out empty where it has gone around a
// multiple of 256 times.
//
// Used by one task. The object is 68 bytes on the device.
class Filler final : public Canvas {
 public:
  // The widest a strip can be, and the most rows it can have.
  static constexpr std::size_t kMostWidth = 16384;
  static constexpr std::size_t kMostRows = 16384;

  // How many cells a strip `width` pixels wide and `rows` rows high needs.
  static constexpr std::size_t CellsFor(std::size_t width, std::size_t rows) noexcept { return (width + 2) * rows; }

  // The most cells one line adds to, in a strip of this size.
  static constexpr std::uint32_t MostCellsPerLine(std::uint32_t width, std::uint32_t rows) noexcept {
    return width + (4 * rows) + 4;
  }

  Filler() = default;

  // Sets the strip to draw into. `gray` is the strip's rows, one after another,
  // each `width` bytes, one byte per pixel from black (0) to white (255): the
  // caller owns them, and the filler draws over them without clearing them.
  // `top` is the picture row of the first of them. `cells` is the working
  // memory: CellsFor() cells or more.
  //
  // False, and nothing can be drawn, if the strip is empty or too large, `gray`
  // does not hold a whole number of rows, `top` is more than a million rows
  // from the picture's first row, or there are too few cells.
  [[nodiscard]] bool Begin(std::span<std::uint8_t> gray, std::size_t width, std::int32_t top,
                           std::span<std::int16_t> cells) noexcept;

  // The outline of a shape, in the picture's pixels. The filler closes an open
  // outline with a line back to its start.
  void MoveTo(Point to) noexcept override;
  void LineTo(Point to) noexcept override;
  void Close() noexcept override;

  // Lays everything outlined since the last Fill() over the strip, in `gray`.
  // With an `opacity` below 255, what lies underneath shows through.
  void Fill(FillRule rule, std::uint8_t gray, std::uint8_t opacity = 255) noexcept override;

  // The same, clipped to a box of the picture from `from` to `to`, in pixels:
  // the filler draws nothing outside the box, and reduces the coverage of a
  // pixel that an edge of the box crosses by the fraction of the pixel that
  // lies outside. An empty box draws nothing. The fill consumes everything
  // outlined all the same.
  void Fill(FillRule rule, std::uint8_t gray, std::uint8_t opacity, Point from, Point to) noexcept override;

  // The same two, with each pixel's gray from `ramp`, and its opacity the
  // product of the ramp's alpha there and `opacity`. Each pixel costs a few
  // more additions and a lookup in the ramp.
  void Fill(FillRule rule, const GrayRamp& ramp, std::uint8_t opacity) noexcept override;
  void Fill(FillRule rule, const GrayRamp& ramp, std::uint8_t opacity, Point from, Point to) noexcept override;

  // The strip that Begin() set: its width in pixels, the picture row of its
  // first row, and how many rows it has. No rows if Begin() rejected it.
  std::int32_t Width() const noexcept override { return width_; }
  std::int32_t Top() const noexcept override { return top_ / 256; }
  std::int32_t Rows() const noexcept override { return rows_; }

  // A position in 256ths of a pixel, the precision to which the filler places
  // lines: where MoveTo() and LineTo() put a point.
  struct Place {
    std::int32_t x = 0;
    std::int32_t y = 0;

    friend bool operator==(const Place&, const Place&) = default;
  };
  // The furthest either way that PlaceOf() can put a point.
  static constexpr std::int32_t kFurthestPlace = 134217728;
  static Place PlaceOf(Point point) noexcept;

  // Adds a line that is already placed, as LineTo() would add it, without
  // affecting the current outline: this is how a recording of lines is
  // replayed. Both ends must be places that PlaceOf() can return.
  void AddPlaced(Place from, Place to) noexcept { AddLine(from, to); }

  // How many times the filler has added to a cell, and examined a pixel, since
  // Begin(): the work done so far.
  std::uint32_t CellsTouched() const noexcept { return cellsTouched_; }
  std::uint32_t PixelsVisited() const noexcept { return pixelsVisited_; }

 private:
  void CloseOutline() noexcept;
  // Fill(), within the box from `from` to `to` if there is one.
  void FillWithin(FillRule rule, std::uint8_t gray, const GrayRamp* ramp, std::uint8_t opacity, const Place* from,
                  const Place* to) noexcept;
  void AddLine(Place from, Place to) noexcept;
  // A line's part to the left of the strip, from `top` down to `bottom`.
  void AddBeside(std::int32_t top, std::int32_t bottom, std::int32_t sign) noexcept;
  // A line's part across the strip, from (x0, y0) down to (x1, y1).
  void AddAcross(std::int32_t x0, std::int32_t y0, std::int32_t x1, std::int32_t y1, std::int32_t sign) noexcept;
  // The part of a line that lies in one row, from x0 at its top to x1 at its
  // bottom, `height` 256ths of a pixel high: negative for a line that runs
  // upwards.
  void AddSlice(std::int32_t row, std::int32_t x0, std::int32_t x1, std::int32_t height) noexcept;
  void Add(std::int32_t row, std::int32_t pixel, std::int32_t amount) noexcept;

  std::span<std::uint8_t> gray_;
  std::span<std::int16_t> cells_;  // A cell a pixel, row by row; then, for each row, the first and last cell in use.
  std::int32_t width_ = 0;
  std::int32_t rows_ = 0;
  std::int32_t top_ = 0;       // The top of the strip, in 256ths of a pixel,
  std::int32_t bottom_ = 0;    // and its bottom.
  std::int32_t firstRow_ = 0;  // The rows that have cells in use,
  std::int32_t lastRow_ = -1;  // none if the last is before the first.
  Place start_;
  Place current_;
  std::uint32_t cellsTouched_ = 0;
  std::uint32_t pixelsVisited_ = 0;
};

}  // namespace bn::draw
