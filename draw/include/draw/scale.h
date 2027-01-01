#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "draw/divide.h"
#include "draw/row_sink.h"

namespace bn::draw {

// The status of scaling a picture.
enum class ScaleStatus : std::uint8_t {
  kOk = 0,     // No error so far, or the scaling finished.
  kNotBegun,   // Begin() has not been called.
  kBadSize,    // A side is zero, or longer than kMaxSide.
  kNoRoom,     // The caller's memory is too small for the new width.
  kOutOfTurn,  // A row or a part of a row was not the next, was empty, had the wrong width, or arrived while a
               // new row was ready. The scaler accepts no more rows.
};

// Returns the name of a status, for diagnostics: "ok", "not begun", ...
const char* ScaleStatusName(ScaleStatus status) noexcept;

// Scales a picture up or down, one row at a time. "Old" refers to the picture
// that the caller passes, and "new" to the scaled picture. docs/pictures.md
// explains the design.
//
// Call Begin(), and then pass the old rows from the top, whole to Row() or in
// parts to RowPiece(). After each row, call Step() until it returns false. Each
// call that returns true has made one new row and passed it to the sink. If the
// caller passes the next row too early, the scaler stops (kOutOfTurn).
//
// The scaler handles the two axes separately. To shrink an axis, it averages
// the old pixels that a new pixel covers, each weighted by how much of it is
// covered. Every old pixel contributes, so a thin line becomes lighter instead
// of being skipped. To enlarge an axis, it blends the two old pixels nearest to
// the new pixel's center (bilinear interpolation).
//
// The scaler computes in integers, and rounds to the nearest value, with halves
// up. It rounds the weight of a blend to 4096ths, and a pixel of a row at the
// new width to 256ths of a gray. It then rounds each new pixel to a whole gray,
// which is within one gray of the exact result.
//
// Used by one task.
class Scaler final : public RowSink, public RowPieceSink {
 public:
  // The longest side, old or new, that a picture may have. Up to this length,
  // the sums of a new pixel fit in 32 bits.
  static constexpr std::uint32_t kMaxSide = 65535;

  // Returns how many 32-bit words of sums a new width needs: two rows.
  static constexpr std::size_t SumsFor(std::uint32_t newWidth) noexcept { return std::size_t{newWidth} * 2U; }

  // `sums` must hold SumsFor() words for the widest new picture, and `row` one
  // byte for each pixel of its width. Both must outlast the scaler.
  Scaler(std::span<std::uint32_t> sums, std::span<std::uint8_t> row) noexcept;

  Scaler(const Scaler&) = delete;
  Scaler& operator=(const Scaler&) = delete;
  ~Scaler() = default;

  // Prepares to scale a picture of `oldWidth` by `oldHeight` pixels to
  // `newWidth` by `newHeight`, and to pass the new rows to `out`, which must
  // last until the picture is finished. Returns kOk, or the reason for the
  // failure.
  ScaleStatus Begin(std::uint32_t oldWidth, std::uint32_t oldHeight, std::uint32_t newWidth, std::uint32_t newHeight,
                    RowSink& out) noexcept;

  // Accepts the old picture's next row, `y`. Passes nothing to the sink.
  void Row(std::uint32_t y, std::span<const std::uint8_t> gray) noexcept override;
  // Accepts the next part of row `y`, which begins at pixel `x`. RowsTaken()
  // counts the row once the scaler has the last part.
  void RowPiece(std::uint32_t y, std::uint32_t x, std::span<const std::uint8_t> gray) noexcept override;

  // Makes the next new row and passes it to the sink, if the old rows accepted
  // so far are enough for it. Returns whether it made a row.
  [[nodiscard]] bool Step() noexcept;

  ScaleStatus Status() const noexcept { return status_; }
  // Returns whether Step() would make a new row.
  bool Ready() const noexcept;
  // Returns whether the sink has received every new row.
  bool Finished() const noexcept { return status_ == ScaleStatus::kOk && given_ == newHeight_; }
  // Return how many old rows the scaler has accepted, and how many new rows the
  // sink has received.
  std::uint32_t RowsTaken() const noexcept { return taken_; }
  std::uint32_t RowsGiven() const noexcept { return given_; }

 private:
  // Finds the two old pixels that an enlarged axis blends for each new pixel,
  // and their weights, in order from the first new pixel. Next() advances
  // exactly to the next new pixel, without accumulating a rounding error. On
  // the vertical axis, the pixels are rows.
  class Blend {
   public:
    void Begin(std::uint32_t oldSize, std::uint32_t newSize) noexcept;
    void Next() noexcept;
    // Returns the index of the last old pixel whose center is not after the new
    // pixel's center, or -1 if every old pixel's center is after it.
    std::int32_t Before() const noexcept { return before_; }
    // Returns the weight of the old pixel after Before(), from 0 to 4096,
    // rounded.
    std::uint32_t Weight() const noexcept;

   private:
    std::int32_t before_ = 0;
    std::uint32_t remainder_ = 0;  // The weight times twice the new size, exact.
    std::uint32_t oldSize_ = 0;
    std::uint32_t newSize_ = 0;
    Divider twiceNew_;
  };

  // Resizes the next part of the old row to the new width. Calls `put` with the
  // position and the gray, in 256ths, of each new pixel that the part
  // completes. Keeps in `part_` what the next part needs.
  template <typename Put>
  void Across(std::span<const std::uint8_t> gray, Put put) noexcept;

  enum class Vertical : std::uint8_t { kSame, kSmaller, kLarger };

  void Fail(ScaleStatus status) noexcept;

  std::span<std::uint32_t> sums_;
  std::span<std::uint8_t> row_;
  RowSink* out_ = nullptr;
  ScaleStatus status_ = ScaleStatus::kNotBegun;

  std::uint32_t oldWidth_ = 0;
  std::uint32_t oldHeight_ = 0;
  std::uint32_t newWidth_ = 0;
  std::uint32_t newHeight_ = 0;
  Vertical vertical_ = Vertical::kSame;

  std::uint32_t taken_ = 0;  // Old rows accepted.
  std::uint32_t given_ = 0;  // New rows passed to the sink.

  Blend across_;        // If the width grows: the blend of a row's first new pixel.
  Divider byOldWidth_;  // If the width shrinks.
  // The state within an old row, for the next call of RowPiece().
  struct Part {
    std::uint32_t old = 0;   // Old pixels accepted.
    std::uint32_t made = 0;  // New pixels completed.
    // If the width shrinks, the new pixel in progress. Widths are in units of
    // which a new pixel has `oldWidth_`, and an old pixel has `newWidth_`.
    std::uint32_t left = 0;   // The units that are still missing.
    std::uint32_t whole = 0;  // The sum of the old pixels that it covers completely.
    std::uint32_t sum = 0;    // The old pixel that it begins inside, times the units that it covers of that pixel.
    // If the width grows, the blend of the next new pixel, and the last old
    // pixel accepted.
    Blend blend;
    std::uint8_t last = 0;
  } part_;

  // If the height shrinks.
  std::uint32_t current_ = 0;  // The index, 0 or 1, of the row of sums for the new row in progress.
  std::uint32_t filled_ = 0;   // The units that the new row has received, of `oldHeight_`.
  bool waiting_ = false;       // Whether the other row of sums holds a complete new row for Step().
  Divider byUnits_;            // Divides by the units of a new row times 256.

  // If the height grows, the blend of the next new row. The rows of sums then
  // hold the last two old rows accepted: the first holds the even row, and the
  // second holds the odd row.
  Blend down_;
};

}  // namespace bn::draw
