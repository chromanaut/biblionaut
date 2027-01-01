#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "layout/paragraph_setter.h"

// A text measure for tests, in place of a font. A character's first byte alone
// sets its width, so a test can add up the width of any text. The measure also
// counts the requests made of it, and records requests that no caller should
// make.
//
// A hyphen at a line's end has the same width after any piece, unless the test
// sets `hyphenWiderByPlace`. The hyphen is then wider by that amount for each
// byte of the stretch before it, so a test can determine which position's
// hyphen a line received. A real measure can do this if it lays out a line's
// last letters differently.
//
// A style that represents a picture (layout::PictureStyle()) has the widths
// that layout/paragraph_setter.h states, whatever the test sets.

namespace bn::test {

class TestMeasure final : public layout::TextMeasure {
 public:
  // With `each`, every character, space, and hyphen has that width. With 0, the
  // characters have the widths of a made-up face, in which letters differ in
  // width as they do in print.
  explicit TestMeasure(std::uint16_t each = 0) noexcept : each_(each) {}

  // Added to the width of every character, space, and hyphen, times the style's
  // number. In style 2, each character is twice this much wider.
  std::uint16_t widerByStyle = 0;
  // Whether everything has width 0, so that any amount of it fits on a line.
  bool nothingHasWidth = false;
  // Added to a hyphen's width for each byte of the measured stretch before it.
  std::uint16_t hyphenWiderByPlace = 0;
  // The width that a line's end with no hyphen adds after a piece, for each
  // byte of the measured stretch before the piece's end. It adds nothing after
  // the last piece.
  std::uint16_t lineEndWiderByPlace = 0;

  // The number of requests for the widths of pieces, and the bytes of text that
  // those requests covered in total.
  std::size_t calls = 0;
  std::size_t bytes = 0;
  // Whether a caller passed a soft hyphen or a zero width space, which no line
  // shows, and whether a piece began or ended inside a character.
  bool measuredAMark = false;
  bool cutInsideACharacter = false;
  // Whether a caller requested pieces whose ends are out of order, whose last
  // end is not the text's end, or whose count differs from the number of
  // widths, hyphens, or line ends. A caller may pass no line ends.
  bool badPieces = false;

  // Returns the width of the character whose first byte is `first`.
  // Continuation bytes, and a mark over the previous letter, add nothing.
  std::uint16_t CharacterWidth(char first, std::uint16_t style) const noexcept {
    const auto byte = static_cast<std::uint8_t>(first);
    if (nothingHasWidth || (byte & 0xC0U) == 0x80U) {
      return 0;
    }
    if (layout::IsPictureStyle(style)) {
      return layout::PictureWidth(style);
    }
    if (byte == 0xCC || byte == 0xCD) {
      return 0;
    }
    const auto more = static_cast<std::uint16_t>(widerByStyle * style);
    if (each_ != 0) {
      return static_cast<std::uint16_t>(each_ + more);
    }
    const std::string_view narrow = "iljtf.,;:'!|";
    const std::string_view wide = "mwMW";
    std::uint16_t width = 36;
    if (narrow.find(first) != std::string_view::npos) {
      width = 18;
    } else if (wide.find(first) != std::string_view::npos) {
      width = 54;
    } else if (first >= 'A' && first <= 'Z') {
      width = 44;
    } else if (first == '-') {
      width = 22;
    } else if (byte >= 0xC0) {
      width = 40;
    }
    return static_cast<std::uint16_t>(width + more);
  }

  // Returns the sum of the widths of the characters of `text`.
  std::uint32_t WidthOf(std::string_view text, std::uint16_t style) const noexcept {
    std::uint32_t width = 0;
    for (const char ch : text) {
      width += CharacterWidth(ch, style);
    }
    return width;
  }

  using layout::TextMeasure::Measure;
  void Measure(std::string_view text, std::uint16_t style, std::span<const std::uint8_t> ends,
               std::span<std::uint16_t> widths, std::span<std::uint16_t> hyphens,
               std::span<std::uint16_t> lineEnds) noexcept override {
    ++calls;
    bytes += text.size();
    if (text.find("\xC2\xAD") != std::string_view::npos || text.find("\xE2\x80\x8B") != std::string_view::npos) {
      measuredAMark = true;
    }
    if (ends.empty() || ends.size() != widths.size() || ends.size() != hyphens.size() ||
        (!lineEnds.empty() && ends.size() != lineEnds.size()) || ends.back() != text.size()) {
      badPieces = true;
      return;
    }
    std::size_t from = 0;
    for (std::size_t i = 0; i < ends.size(); ++i) {
      const std::size_t end = ends[i];
      if (end <= from || end > text.size()) {
        badPieces = true;
        return;
      }
      if ((static_cast<std::uint8_t>(text[from]) & 0xC0U) == 0x80U) {
        cutInsideACharacter = true;
      }
      widths[i] = static_cast<std::uint16_t>(WidthOf(text.substr(from, end - from), style));
      hyphens[i] = HyphenAfter(end, style);
      if (!lineEnds.empty()) {
        lineEnds[i] = end == text.size() ? 0 : LineEndAfter(end, style);
      }
      from = end;
    }
  }

  std::uint16_t SpaceWidth(std::uint16_t style) noexcept override {
    const int number = layout::IsPictureStyle(style) ? 0 : style;
    return nothingHasWidth ? 0 : static_cast<std::uint16_t>((each_ != 0 ? each_ : 18) + (widerByStyle * number));
  }

  // Returns the width of a hyphen at a line's end, without
  // `hyphenWiderByPlace`.
  std::uint16_t HyphenWidth(std::uint16_t style) const noexcept {
    return nothingHasWidth || layout::IsPictureStyle(style)
               ? 0
               : static_cast<std::uint16_t>((each_ != 0 ? each_ : 22) + (widerByStyle * style));
  }
  // Returns the width of a hyphen after `before` bytes of a measured stretch.
  std::uint16_t HyphenAfter(std::size_t before, std::uint16_t style) const noexcept {
    return nothingHasWidth || layout::IsPictureStyle(style)
               ? 0
               : static_cast<std::uint16_t>(HyphenWidth(style) + (hyphenWiderByPlace * before));
  }
  // Returns the width that a line's end with no hyphen adds after `before`
  // bytes of a measured stretch that continues.
  std::uint16_t LineEndAfter(std::size_t before, std::uint16_t style) const noexcept {
    return nothingHasWidth || layout::IsPictureStyle(style) ? 0
                                                            : static_cast<std::uint16_t>(lineEndWiderByPlace * before);
  }

 private:
  std::uint16_t each_;
};

}  // namespace bn::test
