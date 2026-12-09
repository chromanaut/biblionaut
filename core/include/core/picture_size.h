#pragma once

#include <cstddef>
#include <cstdint>

#include "core/byte_source.h"

// Reading a picture's size from the start of its file. Importing a chapter
// needs this from whatever code can read pictures, without depending on how
// that code reads them.

namespace bn::core {

// The kinds of picture a book's package can name.
enum class PictureKind : std::uint8_t { kOther, kJpeg, kPng, kGif, kSvg };

// Reads a picture's size in pixels from the start of its file, a bounded
// piece at a time:
//
//   Begin(source, kind)
//   Step() until it returns false
//   Size(width, height)
//
// Used by one task, and for one picture at a time.
class PictureSizer {
 public:
  // Prepares to read the size of a picture of `kind` from `source`, which
  // must stay alive until the reading is done. Reads nothing yet.
  virtual void Begin(ByteSource& source, PictureKind kind) noexcept = 0;
  // Does the next piece of the reading. Returns true if there is more to do.
  [[nodiscard]] virtual bool Step() noexcept = 0;
  // After Step() has returned false: returns whether the size was found,
  // and if so sets the picture's width and height, each at least one pixel.
  [[nodiscard]] virtual bool Size(std::uint32_t& width, std::uint32_t& height) const noexcept = 0;
  // The most bytes one Step() reads from its source, whatever the file.
  virtual std::size_t MostBytesPerStep() const noexcept = 0;

 protected:
  ~PictureSizer() = default;  // Never destroyed through the interface.
};

}  // namespace bn::core
