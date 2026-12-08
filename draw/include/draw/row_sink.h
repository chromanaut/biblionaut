#pragma once

#include <cstdint>
#include <span>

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
  // stay unchanged only until that piece is next asked to continue.
  virtual void Row(std::uint32_t y, std::span<const std::uint8_t> gray) noexcept = 0;

 protected:
  ~RowSink() = default;  // Never destroyed through the interface.
};

}  // namespace bn::draw
