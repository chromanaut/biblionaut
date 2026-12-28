#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "layout/paragraph_setter.h"

// A text measure for tests, in place of a font. Each character's width follows
// from its first byte alone, so a test can compute the width of any text by
// adding up. It also counts the requests made of it, and records anything that
// it received and should not have received.
//
// A hyphen shown at a line's end has the same width after any piece, unless the
// test sets `hyphenWiderByPlace`. Then the hyphen is wider by that amount for
// each byte of the stretch before it, as a measure that lays out a line's last
// letters differently would make it, so that a test can determine which
// position's hyphen a line received.
//
// A style that stands for a picture (layout::PictureStyle()) has the widths
// that the paragraph setter's header gives it, whatever the test sets.

namespace bn::test {

class TestMeasure final : public layout::TextMeasure {
 public:
  // With `each`, every character, space and hyphen is that wide. With 0, the
  // characters have the widths of a made-up face, in which letters differ in
  // width as they do in print.
  explicit TestMeasure(std::uint16_t each = 0) noexcept : each_(each) {}

  // Added to the width of every character, space and hyphen for each step of
  // the style's number: each character of text in style 2 is twice this much
  // wider.
  std::uint16_t widerByStyle = 0;
  // Everything is 0 wide, whatever it is: any amount of it fits on a line.
  bool nothingHasWidth = false;
  // Added to a hyphen's width for each byte of the stretch measured that
  // comes before it.
  std::uint16_t hyphenWiderByPlace = 0;
  // What ending a line with nothing shown adds after a piece, for each byte
  // of the stretch measured that comes before the piece's end, except after
  // the last piece, where it adds nothing.
  std::uint16_t lineEndWiderByPlace = 0;

  // The requests made of it: how many times a caller requested the widths of
  // pieces, and how many bytes of text those requests covered in all.
  std::size_t calls = 0;
  std::size_t bytes = 0;
  // It received a soft hyphen or a zero width space to measure, which appear
  // on no line, or a piece that begins or ends inside a character.
  bool measuredAMark = false;
  bool cutInsideACharacter = false;
  // It received a request for pieces whose ends are out of order, whose last
  // end is not where the text ends, or whose widths, hyphens or line ends
  // (unless it was given none) are not as many as its pieces.
  bool badPieces = false;

  // The width of one character, whose first byte is `first`. A character's
  // continuation bytes, and a mark placed over the letter before it, add
  // nothing.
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

  // How wide `text` is: its characters' widths added up.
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

  // The width of the hyphen shown at a line's end, when its position makes no
  // difference to it.
  std::uint16_t HyphenWidth(std::uint16_t style) const noexcept {
    return nothingHasWidth || layout::IsPictureStyle(style)
               ? 0
               : static_cast<std::uint16_t>((each_ != 0 ? each_ : 22) + (widerByStyle * style));
  }
  // The width of the hyphen shown after `before` bytes of a measured stretch.
  std::uint16_t HyphenAfter(std::size_t before, std::uint16_t style) const noexcept {
    return nothingHasWidth || layout::IsPictureStyle(style)
               ? 0
               : static_cast<std::uint16_t>(HyphenWidth(style) + (hyphenWiderByPlace * before));
  }
  // What ending a line with nothing shown adds after `before` bytes of a
  // measured stretch that goes on.
  std::uint16_t LineEndAfter(std::size_t before, std::uint16_t style) const noexcept {
    return nothingHasWidth || layout::IsPictureStyle(style) ? 0
                                                            : static_cast<std::uint16_t>(lineEndWiderByPlace * before);
  }

 private:
  std::uint16_t each_;
};

}  // namespace bn::test
