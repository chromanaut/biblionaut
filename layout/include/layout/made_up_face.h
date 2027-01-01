#pragma once

#include <cstdint>
#include <span>
#include <string_view>

#include "layout/paragraph_setter.h"

namespace bn::layout {

// Measures text without a font, in a face with made-up widths. The layout
// tools, the layout check, and the pages check lay out text in it, so their
// results do not depend on a fonts image.
//
// The width of a character depends only on its first byte, so a person can add
// up the width of a line. Widths are in quarters of a pixel:
//
//   i l j t f . , ; : ' ! |              18
//   m w M W                              54
//   any other capital                    44
//   any other character of one byte      36
//   a hyphen, in the text or added       22
//   a space between words                18
//   a character of two or more bytes     40
//   a combining mark, U+0300 to U+036F    0
//
// These are the widths in style 0. Each later style adds 4 to every width but
// 0. In a picture's style (PictureStyle()), a character is as wide as the style
// states, a space is 18, and a hyphen is 0.
class MadeUpFace final : public TextMeasure {
 public:
  // Returns the width of the character that begins with byte `first`. Returns 0
  // for a continuation byte, and for the first byte of a combining mark.
  static std::uint16_t CharacterWidth(char first, std::uint16_t style) noexcept;

  using TextMeasure::Measure;
  void Measure(std::string_view text, std::uint16_t style, std::span<const std::uint8_t> ends,
               std::span<std::uint16_t> widths, std::span<std::uint16_t> hyphens,
               std::span<std::uint16_t> lineEnds) noexcept override;
  std::uint16_t SpaceWidth(std::uint16_t style) noexcept override;
  // Returns the width of a hyphen that the setter adds at a line's end.
  static std::uint16_t HyphenWidth(std::uint16_t style) noexcept;

  // The number of bytes that all calls of Measure() have measured.
  std::uint64_t BytesMeasured() const noexcept { return bytesMeasured_; }

 private:
  std::uint64_t bytesMeasured_ = 0;
};

}  // namespace bn::layout
