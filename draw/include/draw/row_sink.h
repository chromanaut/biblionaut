#pragma once

#include <cstdint>
#include <span>

namespace bn::draw {

// Receives a picture's rows of gray, one at a time, from the top. The JPEG and
// GIF readers pass their rows to the scaler through this interface, and the
// scaler passes on the rows of the resized picture. docs/pictures.md explains
// how the pieces fit together.
class RowSink {
 public:
  // Receives row `y`, counted from 0 at the top. `gray` holds every pixel of
  // the row, from the left, one byte each, from black (0) to white (255). The
  // caller may overwrite the pixels as soon as Row() returns.
  virtual void Row(std::uint32_t y, std::span<const std::uint8_t> gray) noexcept = 0;

 protected:
  ~RowSink() = default;  // Never destroyed through the interface.
};

// Receives the same rows a part at a time. The PNG reader (draw/png.h) uses
// this interface, because it has no memory for a whole row of gray. The scaler
// implements both interfaces.
class RowPieceSink {
 public:
  // Receives one or more pixels of row `y`, from pixel `x` on, as in
  // RowSink::Row(). The parts of a row arrive in order from the left without
  // gaps, and the last part ends at the picture's right edge. The next row
  // begins only after that.
  virtual void RowPiece(std::uint32_t y, std::uint32_t x, std::span<const std::uint8_t> gray) noexcept = 0;

 protected:
  ~RowPieceSink() = default;  // Never destroyed through the interface.
};

}  // namespace bn::draw
