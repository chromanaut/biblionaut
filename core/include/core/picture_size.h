#pragma once

#include <cstddef>
#include <cstdint>

#include "core/byte_source.h"

// The interface through which the chapter importer reads the size of a picture,
// so that the importer does not depend on the code that decodes pictures.
// draw/picture_size.h implements it.

namespace bn::core {

// The kinds of picture a book's package can name.
enum class PictureKind : std::uint8_t { kOther, kJpeg, kPng, kGif, kSvg };

// Reads a picture's size in pixels from the start of its file, in steps of
// bounded size:
//
//   Begin(source, kind)
//   Step() until it returns false
//   Size(width, height)
//
// Only one task may use it, for one picture at a time.
class PictureSizer {
 public:
  // Prepares to read the size of a picture of `kind` from `source`, which must
  // outlast the reading. Reads nothing yet.
  virtual void Begin(ByteSource& source, PictureKind kind) noexcept = 0;
  // Does the next step. Returns whether there is more to do.
  [[nodiscard]] virtual bool Step() noexcept = 0;
  // Returns whether the sizer found the size, and if so sets the width and the
  // height, each at least 1. Call this after Step() has returned false.
  [[nodiscard]] virtual bool Size(std::uint32_t& width, std::uint32_t& height) const noexcept = 0;
  // Returns the most bytes that one Step() reads from the source, for any file.
  virtual std::size_t MostBytesPerStep() const noexcept = 0;

 protected:
  ~PictureSizer() = default;  // Never destroyed through the interface.
};

}  // namespace bn::core
