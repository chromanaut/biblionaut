#pragma once

#include <cstdint>
#include <span>

// How the pieces that take a picture from a book to the panel pass its rows to
// one another: whole (RowSink), or a part of a row at a time (RowPieceSink).

namespace bn::draw {

// Receives a picture's rows of gray, top first, one at a time. The pieces
// that take a picture from a book to the panel pass rows to one another
// through this interface: a picture's reader passes its rows to the scaler,
// which passes the rows of the picture at the size at which it is shown to
// whatever comes next.
class RowSink {
 public:
  // Row `y` of the picture, counted from 0 at the top. `gray` is its pixels
  // from the left, one byte each, from black (0) to white (255): as many as
  // the picture is wide. The piece that calls Row() owns the pixels, which
  // stay unchanged only until the next call to that piece.
  virtual void Row(std::uint32_t y, std::span<const std::uint8_t> gray) noexcept = 0;

 protected:
  ~RowSink() = default;  // Never destroyed through the interface.
};

// Receives the same rows a part at a time, from a reader that has no room for
// a whole row of gray: the PNG reader (draw/png.h), whose rows can have far
// more bytes than pixels. The scaler accepts rows either way.
class RowPieceSink {
 public:
  // Pixels of row `y` from pixel `x` on, as in RowSink::Row(): at least one.
  // The parts of a row come from the left, each from where the one before it
  // ended, and all of a row's parts come before the next row's. The last one
  // ends at the picture's right edge.
  virtual void RowPiece(std::uint32_t y, std::uint32_t x, std::span<const std::uint8_t> gray) noexcept = 0;

 protected:
  ~RowPieceSink() = default;  // Never destroyed through the interface.
};

}  // namespace bn::draw
