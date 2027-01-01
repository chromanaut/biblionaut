#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "draw/fixed.h"
#include "draw/flatten.h"

namespace bn::draw {

// Determines which points are inside an outline that crosses itself or contains
// other outlines. A point's winding number is how many more times the outline
// goes around the point in one direction than in the other.
enum class FillRule : std::uint8_t {
  kNonZero,  // The points whose winding number is not 0.
  kEvenOdd,  // The points whose winding number is odd.
};

// A gray that changes linearly in one direction across the picture, for a
// linear gradient. The position of a pixel's center along the ramp determines
// the pixel's gray.
struct GrayRamp {
  // Positions along the ramp are in 1/kOne-ths: 0 at its start, kOne at its
  // end.
  static constexpr std::int64_t kOne = 16777216;
  // kMostStep is the largest magnitude of `across` and of `down`, and kFurthest
  // is the largest magnitude of `at`. The filler clamps larger values.
  static constexpr std::int64_t kMostStep = 1099511627776;
  static constexpr std::int64_t kFurthest = 1152921504606846976;

  // The gray beyond either end of the ramp: the gray at that end, the ramp
  // repeated in alternating directions, or the ramp repeated from its start.
  enum class Spread : std::uint8_t { kPad, kReflect, kRepeat };

  // `at` is the position along the ramp of the center of the picture's top left
  // pixel. `across` and `down` are the changes of the position for each pixel
  // to the right and for each pixel down.
  std::int64_t at = 0;
  std::int64_t across = 0;
  std::int64_t down = 0;

  // The stops: the offset of each along the ramp, from 0 to kOne, and its gray
  // and alpha. Begin() raises an offset that is below the previous stop's to
  // that offset. Between two stops, the gray and the alpha change linearly, and
  // two stops at the same offset make a step. Before the first stop and after
  // the last, the ramp has the gray and the alpha of that stop.
  static constexpr std::size_t kMostStops = 8;
  std::array<std::int32_t, kMostStops> offsets{};
  std::size_t stops = 0;
  std::array<std::uint8_t, kMostStops> grays{};
  std::array<std::uint8_t, kMostStops> alphas{};
  Spread spread = Spread::kPad;

  // Computes how fast the gray and the alpha change in each segment of the
  // ramp. Call this after you set the stops, and before a fill.
  void Begin() noexcept;
  // Returns the gray and the alpha at position `along`, which may be beyond the
  // ends (`spread`). Without stops, both are 0.
  void At(std::int64_t along, std::uint8_t& gray, std::uint8_t& alpha) const noexcept;

 private:
  // For each stop, the change of the gray and of the alpha, in 2^24ths, for
  // each 1/kOne-th of the ramp between the previous stop and this stop.
  std::array<std::int64_t, kMostStops> grayRates_{};
  std::array<std::int64_t, kMostStops> alphaRates_{};
};

// Receives the lines of each shape's outline, in the picture's pixels, and then
// a call to Fill(), which consumes the lines since the previous Fill().
// SvgRenderer draws into a Canvas. A Filler draws the lines into a strip of the
// picture as they arrive, and a SpoolWriter (draw/spool.h) records them.
//
// Width(), Top(), and Rows() return the part of the picture that the canvas
// needs, so that the flattener can pass a curve outside that part as a single
// line.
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

// Fills outlines with a gray, in one strip of a picture at a time. docs/svg.md
// explains the design.
//
// Call Begin() for a strip. Then, for each shape, pass the shape's lines,
// directly or through a PathFlattener, and call Fill(), which draws the shape
// over what the strip already holds. Edges are antialiased: the filler computes
// how much of each pixel the shape covers.
//
// The filler adds each line to the cells of the pixels that the line crosses,
// and does not store the line. So the memory depends on the size of the strip,
// and not on the drawing. To draw a picture taller than the strip, pass the
// whole drawing again for each strip. The division into strips does not change
// the picture.
//
// A line may be anywhere, even outside the strip. It adds to at most
// MostCellsPerLine() cells, and Fill() examines each pixel of the strip at most
// once.
//
// A cell counts coverage for its pixel as a whole. If two edges of a shape
// cross or coincide in the pixel, the cell adds up the two parts as if they
// were side by side. The coverage of that pixel can then be inexact. A cell
// also wraps: with kNonZero, the filler leaves a pixel empty if its winding
// number is a multiple of 256. This does not affect kEvenOdd.
//
// Used by one task.
class Filler final : public Canvas {
 public:
  // The largest width of a strip, and its largest number of rows.
  static constexpr std::size_t kMostWidth = 16384;
  static constexpr std::size_t kMostRows = 16384;

  // Returns how many cells a strip `width` pixels wide and `rows` rows high
  // needs.
  static constexpr std::size_t CellsFor(std::size_t width, std::size_t rows) noexcept { return (width + 2) * rows; }

  // Returns the largest number of cells that one line can add to in such a
  // strip.
  static constexpr std::uint32_t MostCellsPerLine(std::uint32_t width, std::uint32_t rows) noexcept {
    return width + (4 * rows) + 4;
  }

  Filler() = default;

  // Sets the strip to draw into. `gray` holds the strip's rows, one byte per
  // pixel from black (0) to white (255), and `width` bytes per row. The filler
  // draws over them without clearing them. `top` is the picture row of the
  // strip's first row. `cells` is working memory of at least CellsFor() cells.
  // Both spans must outlast the drawing.
  //
  // Returns false if the strip is empty or too large, or if `gray` does not
  // hold a whole number of rows. Also returns false if `top` is more than about
  // a million rows from the picture's first row, or if there are too few cells.
  // The filler then draws nothing.
  [[nodiscard]] bool Begin(std::span<std::uint8_t> gray, std::size_t width, std::int32_t top,
                           std::span<std::int16_t> cells) noexcept;

  // The outline of a shape, in the picture's pixels. MoveTo() and Fill() close
  // an open outline with a line to its start.
  void MoveTo(Point to) noexcept override;
  void LineTo(Point to) noexcept override;
  void Close() noexcept override;

  // Draws the shape outlined since the last Fill() over the strip, in `gray`.
  // At an `opacity` below 255, what is underneath shows through.
  void Fill(FillRule rule, std::uint8_t gray, std::uint8_t opacity = 255) noexcept override;

  // Draws the shape clipped to the box from `from` to `to`, in the picture's
  // pixels. If an edge of the box crosses a pixel, the filler multiplies the
  // pixel's coverage by the fraction of the pixel inside the box. An empty box
  // draws nothing, but the call still consumes the outline.
  void Fill(FillRule rule, std::uint8_t gray, std::uint8_t opacity, Point from, Point to) noexcept override;

  // Draws the shape with each pixel's gray from `ramp`. The pixel's opacity is
  // the product of the ramp's alpha there and `opacity`.
  void Fill(FillRule rule, const GrayRamp& ramp, std::uint8_t opacity) noexcept override;
  void Fill(FillRule rule, const GrayRamp& ramp, std::uint8_t opacity, Point from, Point to) noexcept override;

  // The strip that Begin() set: its width in pixels, the picture row of its
  // first row, and its number of rows, which is 0 if Begin() returned false.
  std::int32_t Width() const noexcept override { return width_; }
  std::int32_t Top() const noexcept override { return top_ / 256; }
  std::int32_t Rows() const noexcept override { return rows_; }

  // A position in 256ths of a pixel, to which the filler rounds the points that
  // MoveTo() and LineTo() receive.
  struct Place {
    std::int32_t x = 0;
    std::int32_t y = 0;

    friend bool operator==(const Place&, const Place&) = default;
  };
  // The largest distance from 0 of a coordinate that PlaceOf() returns.
  static constexpr std::int32_t kFurthestPlace = 134217728;
  static Place PlaceOf(Point point) noexcept;

  // Adds a line between two rounded points, without affecting the current
  // outline. The code that replays recorded lines calls this function. Both
  // ends must be places that PlaceOf() can return.
  void AddPlaced(Place from, Place to) noexcept { AddLine(from, to); }

  // How many times the filler has added to a cell, and how many pixels it has
  // examined, since Begin().
  std::uint32_t CellsTouched() const noexcept { return cellsTouched_; }
  std::uint32_t PixelsVisited() const noexcept { return pixelsVisited_; }

 private:
  void CloseOutline() noexcept;
  // Draws for every Fill(). `ramp` is null for a plain gray, and `from` and
  // `to` are null without a box.
  void FillWithin(FillRule rule, std::uint8_t gray, const GrayRamp* ramp, std::uint8_t opacity, const Place* from,
                  const Place* to) noexcept;
  void AddLine(Place from, Place to) noexcept;
  // Adds the part of a line to the left of the strip, from `top` down to
  // `bottom`.
  void AddBeside(std::int32_t top, std::int32_t bottom, std::int32_t sign) noexcept;
  // Adds the part of a line across the strip, from (x0, y0) down to (x1, y1).
  void AddAcross(std::int32_t x0, std::int32_t y0, std::int32_t x1, std::int32_t y1, std::int32_t sign) noexcept;
  // Adds the part of a line in one row, from x0 at its top to x1 at its bottom.
  // `height` is in 256ths of a pixel, and negative for a line that runs
  // upward.
  void AddSlice(std::int32_t row, std::int32_t x0, std::int32_t x1, std::int32_t height) noexcept;
  void Add(std::int32_t row, std::int32_t pixel, std::int32_t amount) noexcept;

  std::span<std::uint8_t> gray_;
  std::span<std::int16_t> cells_;  // One cell per pixel, row by row. Then, for each row, its first and last used cell.
  std::int32_t width_ = 0;
  std::int32_t rows_ = 0;
  std::int32_t top_ = 0;       // The top of the strip, in 256ths of a pixel.
  std::int32_t bottom_ = 0;    // The bottom of the strip, in 256ths of a pixel.
  std::int32_t firstRow_ = 0;  // The first row with a used cell.
  std::int32_t lastRow_ = -1;  // The last row with a used cell, or less than firstRow_ if there is none.
  Place start_;
  Place current_;
  std::uint32_t cellsTouched_ = 0;
  std::uint32_t pixelsVisited_ = 0;
};

}  // namespace bn::draw
