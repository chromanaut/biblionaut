#pragma once

#include <cstddef>
#include <cstdint>

#include "core/byte_source.h"

// Finding how large a picture is from the start of its file: what importing
// a chapter asks of whoever can read pictures, without knowing how.

namespace bn::core {

// The kinds of picture a book's package can name.
enum class PictureKind : std::uint8_t { kOther, kJpeg, kPng, kGif, kSvg };

// Reads a picture's size in pixels from the start of its file, a bounded
// piece at a time:
//
//   Begin(source, kind)
//   Step() until it says there is no more
//   Size(width, height)
//
// Used by one task, and for one picture at a time.
class PictureSizer {
 public:
  // Gets ready to read the size of a picture of `kind` from `source`,
  // which has to last until the reading is over. Reads nothing yet.
  virtual void Begin(ByteSource& source, PictureKind kind) noexcept = 0;
  // Does the next piece of the reading. True if there is more to do.
  [[nodiscard]] virtual bool Step() noexcept = 0;
  // Once Step() has said there is no more: whether the size was found, and
  // if so the picture's width and height, each at least one pixel.
  [[nodiscard]] virtual bool Size(std::uint32_t& width, std::uint32_t& height) const noexcept = 0;
  // The most bytes one Step() takes from its source, whatever the file.
  virtual std::size_t MostBytesPerStep() const noexcept = 0;

 protected:
  ~PictureSizer() = default;  // Never destroyed through the interface.
};

}  // namespace bn::core
