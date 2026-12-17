#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "draw/divide.h"
#include "draw/row_sink.h"

// Scales a picture up or down, one row at a time.
//
// The picture's rows come in through Row(), top first, as a picture's reader
// passes them on (the scaler is a RowSink), or a part of a row at a time
// through RowPiece() (it is a RowPieceSink too), and the rows of the picture at
// its new size go out to another RowSink, one at each call of Step(). The
// scaler keeps only what the rows still to come need: at most two rows of
// the new width.
//
// The scaler handles each axis independently, so a picture can be made
// narrower and taller at once:
//
//   - Downscaling: each new pixel is the average of the old pixels it
//     covers, each weighted by how much of it is covered. The scaler drops
//     no old pixel, so a line one pixel wide in a large picture is still
//     there in a small one, lighter because it is spread out.
//   - Upscaling: each new pixel is a blend of the two old pixels nearest its
//     center, weighted by how near each is (bilinear). Beyond the center of
//     the first or the last old pixel, the scaler uses that pixel unchanged.
//   - The same size: the old pixels unchanged.
//
// The scaler averages the grays as stored, not the light they represent. A
// picture's grays are already spaced so that their steps look about even,
// and averaging them as stored keeps thin dark lines darker than averaging
// light would.
//
// The scaler uses integer arithmetic and rounds three times, each time to
// the nearest value with halves rounded up: a blend's weight, to 4096ths of
// the way from one old pixel to the next; a pixel of a row resized to the
// new width, to 256ths of a gray level; and a new pixel, once it is also
// resized to the new height, to a whole gray level. So every new pixel is
// within one gray level of the same computation in real arithmetic. The
// scaler does no division per pixel: it converts each divisor that every
// pixel of a row shares into a multiplier once (draw/divide.h), which yields
// the same quotient.
//
// The caller supplies the memory: two rows of the new width at four bytes
// per pixel (SumsFor()), and one at one byte per pixel (the width itself).
//
// Work per call. Row() passes once over the old row and once over the new
// width, and outputs nothing; RowPiece() does its part of that. Step() makes
// one new row and outputs it. When a picture is enlarged vertically, several
// new rows can need one old row, so the caller must have the scaler output
// every new row that an old row has made ready before it passes the next old
// row. The scaler rejects a row passed before then, and the scaling stops
// (kOutOfTurn).
//
// Used by one task.

namespace bn::draw {

// The status of scaling a picture.
enum class ScaleStatus : std::uint8_t {
  kOk = 0,     // No error so far, or the scaling finished.
  kNotBegun,   // Begin() has not been called, or it failed.
  kBadSize,    // A side of zero, or of more than kMaxSide.
  kNoRoom,     // The memory supplied is too small for the new width.
  kOutOfTurn,  // A row passed in that is not the next, not as wide as the picture, past its last row, or passed
               // while new rows were still waiting to be output; or a part of a row that does not begin where the
               // one before it ended, has no pixel, or passes the row's end. The scaler accepts nothing more.
};

// The name of a status, for diagnostics: "ok", "not begun", ...
const char* ScaleStatusName(ScaleStatus status) noexcept;

class Scaler final : public RowSink, public RowPieceSink {
 public:
  // The longest side, old or new, that a picture may have. Up to this, the
  // sums of a new pixel fit in 32 bits.
  static constexpr std::uint32_t kMaxSide = 65535;

  // How many 32-bit words of sums a new width needs.
  static constexpr std::size_t SumsFor(std::uint32_t newWidth) noexcept { return std::size_t{newWidth} * 2U; }

  // `sums` and `row` are the scaler's memory: SumsFor() words, and one byte
  // for each pixel of the new width. The caller supplies both, and they must
  // last as long as the scaler is in use.
  Scaler(std::span<std::uint32_t> sums, std::span<std::uint8_t> row) noexcept;

  Scaler(const Scaler&) = delete;
  Scaler& operator=(const Scaler&) = delete;
  ~Scaler() = default;

  // Prepares to scale a picture of `oldWidth` by `oldHeight` pixels to
  // `newWidth` by `newHeight`, and to pass its rows to `out`, which must
  // last until the picture is finished. Returns kOk, or the reason it
  // cannot.
  ScaleStatus Begin(std::uint32_t oldWidth, std::uint32_t oldHeight, std::uint32_t newWidth, std::uint32_t newHeight,
                    RowSink& out) noexcept;

  // Accepts the old picture's row `y`: the next row, as wide as the picture.
  void Row(std::uint32_t y, std::span<const std::uint8_t> gray) noexcept override;
  // Accepts the old picture's row `y` a part at a time. The row counts as
  // accepted once its last part has come.
  void RowPiece(std::uint32_t y, std::uint32_t x, std::span<const std::uint8_t> gray) noexcept override;

  // Outputs the next new row, if one is ready. Returns whether it output
  // one: call it until it returns false before passing the next old row.
  [[nodiscard]] bool Step() noexcept;

  ScaleStatus Status() const noexcept { return status_; }
  // Whether a new row is ready to be output.
  bool Ready() const noexcept;
  // Whether the scaler has output every new row.
  bool Finished() const noexcept { return status_ == ScaleStatus::kOk && given_ == newHeight_; }
  // How many old rows the scaler has accepted, and how many new rows it has
  // output.
  std::uint32_t RowsTaken() const noexcept { return taken_; }
  std::uint32_t RowsGiven() const noexcept { return given_; }

 private:
  // Where a new pixel or row lies over the old ones when a picture is
  // enlarged: the old one before its center, and how far it is from that
  // one to the next, in 4096ths. Next() advances it one new pixel at a time,
  // exactly.
  class Blend {
   public:
    void Begin(std::uint32_t oldSize, std::uint32_t newSize) noexcept;
    void Next() noexcept;
    // The old one before the new one's center; -1 if that center is before
    // the first old one's.
    std::int32_t Before() const noexcept { return before_; }
    // How far towards the next old one, from 0 to 4096, rounded.
    std::uint32_t Weight() const noexcept;

   private:
    std::int32_t before_ = 0;
    std::uint32_t remainder_ = 0;  // A numerator over twice the new size.
    std::uint32_t oldSize_ = 0;
    std::uint32_t newSize_ = 0;
    Divider twiceNew_;
  };

  // Resizes the next part of the old row to the new width: passes each new
  // pixel that the part completes, in 256ths of a gray level, to `put` with
  // its position, from the left. Keeps in `part_` what the next part needs.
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

  std::uint32_t taken_ = 0;  // Old rows accepted,
  std::uint32_t given_ = 0;  // and new rows output.

  // Horizontally: when upscaling, the walk over the old pixels as it begins
  // each row; when downscaling, a division by the old width.
  Blend across_;
  Divider byOldWidth_;
  // How far an old row has come that is accepted a part at a time.
  struct Part {
    std::uint32_t old = 0;   // How many old pixels have come,
    std::uint32_t made = 0;  // and how many new ones they have completed.
    // When downscaling, the new pixel being made: how many of its units are
    // still to come, the old pixels that it covers completely, added up, and
    // the part of one that it begins with, weighted by its units.
    std::uint32_t left = 0;
    std::uint32_t whole = 0;
    std::uint32_t sum = 0;
    // When upscaling, the walk over the old pixels, and the last old pixel
    // that has come.
    Blend blend;
    std::uint8_t last = 0;
  } part_;

  // Vertically, when downscaling: which of the two rows of sums holds the
  // new row being made, how many of its units it has received, and whether
  // the other holds a complete new row waiting to be output.
  std::uint32_t current_ = 0;
  std::uint32_t filled_ = 0;
  bool waiting_ = false;
  Divider byUnits_;  // Divides by the units of a new row, in 256ths of a gray level.

  // Vertically, when upscaling: the new rows' walk over the old ones. The two
  // rows of sums hold the last two old rows accepted, an even row in the
  // first and an odd one in the second.
  Blend down_;
};

}  // namespace bn::draw
