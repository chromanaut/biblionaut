// The fuzz target for the marker before a list item: its text
// (layout/list_marker.h) for the marker and the number that a book's record
// specifies, and the picture of a marker's shape (draw/marker.h).
//
// The input:
//
//   byte 0       the marker, as a record holds it: any number
//   bytes 1-4    the item's number, low byte first
//   byte 5       the shape to draw, by this byte modulo 3: a disc, a circle
//                or a square
//   bytes 6, 7   the shape's box, its width and its height in pixels
//   byte 8       the room the target provides the picture: the bytes that the
//                picture needs plus this byte read as signed, and never
//                fewer than zero
//
// What must hold for any input:
//
//   - the text is what CSS's predefined counter styles produce, as the
//     target computes it independently: the three bullets, figures, figures
//     with at least two digits, letters for numbers from 1, roman numerals
//     for numbers from 1 to 3999, figures where a style cannot write the
//     number, and a period after a number; and an empty text for none or
//     for a marker that is none of these;
//   - the text is no longer than kMostMarkerBytes;
//   - PaintMarker() draws a shape where its box is not empty and the room is
//     enough, and then it writes nothing past its picture's bytes and
//     overwrites every one of them; where it does not draw the shape, it
//     writes nothing at all;
//   - a square is all ink; a disc and a circle in a square box are unchanged
//     when flipped about either axis or either diagonal, and at no pixel
//     does the circle have more ink than the disc.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "draw/font.h"
#include "draw/marker.h"
#include "fuzz_support.h"
#include "layout/list_marker.h"

namespace {

using bn::draw::MarkerShape;
using bn::draw::PaintMarker;
using bn::draw::PictureBytes;

// The marker's text, worked out here: each style as CSS defines it.
std::string Expected(std::uint8_t marker, std::uint32_t number) {
  std::string figures = std::to_string(number) + ".";
  switch (marker) {
    case 1:
      return "\xE2\x80\xA2";
    case 2:
      return "\xE2\x97\xA6";
    case 3:
      return "\xE2\x96\xAA";
    case 4:
      return figures;
    case 5:
      return (number < 10 ? "0" : "") + figures;
    case 6:
    case 7: {
      if (number == 0) {
        return figures;
      }
      // The digits of a number written in letters, from the last: each digit
      // is a letter, counting a as one, so 26 is z and 27 is aa.
      std::string letters;
      std::uint64_t left = number;
      while (left > 0) {
        const std::uint64_t place = (left - 1) % 26;
        letters.insert(letters.begin(), static_cast<char>((marker == 6 ? 'a' : 'A') + static_cast<int>(place)));
        left = (left - 1) / 26;
      }
      return letters + ".";
    }
    case 8:
    case 9: {
      if (number == 0 || number > 3999) {
        return figures;
      }
      // Thousands, hundreds, tens and ones, each from its own row.
      static const std::array<std::array<const char*, 10>, 4> kDigits = {{
          {"", "m", "mm", "mmm", "", "", "", "", "", ""},
          {"", "c", "cc", "ccc", "cd", "d", "dc", "dcc", "dccc", "cm"},
          {"", "x", "xx", "xxx", "xl", "l", "lx", "lxx", "lxxx", "xc"},
          {"", "i", "ii", "iii", "iv", "v", "vi", "vii", "viii", "ix"},
      }};
      std::string numerals = std::string(kDigits[0][number / 1000]) + kDigits[1][(number / 100) % 10] +
                             kDigits[2][(number / 10) % 10] + kDigits[3][number % 10];
      if (marker == 9) {
        std::transform(numerals.begin(), numerals.end(), numerals.begin(),
                       [](char ch) { return static_cast<char>(ch - 'a' + 'A'); });
      }
      return numerals + ".";
    }
    default:
      return "";
  }
}

// Returns a pixel's ink from a picture in the format of a glyph's picture.
int InkAt(const std::vector<std::uint8_t>& picture, std::size_t pixel) {
  const unsigned byte = picture[(2 * pixel) / 8];
  return static_cast<int>((byte >> (6U - ((2 * pixel) % 8))) & 3U);
}

}  // namespace

// NOLINTNEXTLINE(readability-identifier-naming)
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  bn::fuzz::Input input(data, size);
  const std::uint8_t marker = input.Byte();
  const std::uint32_t number = input.Number16() | (input.Number16() << 16U);
  const auto shape = static_cast<MarkerShape>(input.Byte() % 3);
  const std::uint8_t width = input.Byte();
  const std::uint8_t height = input.Byte();
  const auto more = static_cast<std::int8_t>(input.Byte());

  std::array<char, bn::layout::kMostMarkerBytes> room{};
  const std::string_view text = bn::layout::MarkerText(marker, number, room);
  BN_FUZZ_CHECK(text.size() <= bn::layout::kMostMarkerBytes, "a marker's text is longer than there is room for");
  BN_FUZZ_CHECK(std::string(text) == Expected(marker, number), "a marker's text is not what CSS writes");

  // The picture, and a canary after it.
  const std::size_t bytes = PictureBytes(width, height);
  const auto given = static_cast<std::size_t>(std::max<std::int64_t>(static_cast<std::int64_t>(bytes) + more, 0));
  std::vector<std::uint8_t> picture(given + 16, 0xA5);
  const bool drawn = PaintMarker(shape, width, height, std::span(picture).first(given));
  BN_FUZZ_CHECK(drawn == (width != 0 && height != 0 && given >= bytes), "a shape is drawn, or not, otherwise");
  if (!drawn) {
    BN_FUZZ_CHECK(std::all_of(picture.begin(), picture.end(), [](std::uint8_t byte) { return byte == 0xA5; }),
                  "a shape not drawn wrote something");
    return 0;
  }
  BN_FUZZ_CHECK(std::all_of(picture.begin() + static_cast<std::ptrdiff_t>(bytes), picture.end(),
                            [](std::uint8_t byte) { return byte == 0xA5; }),
                "a shape wrote past its picture");
  const std::size_t pixels = std::size_t{width} * height;
  // The bits after the last pixel in the last byte are zero.
  if (pixels % 4 != 0) {
    const auto unused = static_cast<std::uint8_t>((1U << (8U - (2U * (pixels % 4)))) - 1U);
    BN_FUZZ_CHECK((picture[bytes - 1] & unused) == 0, "a shape's picture has something past its last pixel");
  }
  if (shape == MarkerShape::kSquare) {
    for (std::size_t pixel = 0; pixel < pixels; ++pixel) {
      BN_FUZZ_CHECK(InkAt(picture, pixel) == 3, "a square is not all ink");
    }
    return 0;
  }
  if (width == height) {
    const std::size_t side = width;
    std::vector<std::uint8_t> disc(bytes + 16, 0);
    BN_FUZZ_CHECK(PaintMarker(MarkerShape::kDisc, width, height, disc), "a disc in the same box was not drawn");
    for (std::size_t y = 0; y < side; ++y) {
      for (std::size_t x = 0; x < side; ++x) {
        const int ink = InkAt(picture, (y * side) + x);
        BN_FUZZ_CHECK(ink == InkAt(picture, (x * side) + y) && ink == InkAt(picture, (y * side) + (side - 1 - x)) &&
                          ink == InkAt(picture, ((side - 1 - y) * side) + x),
                      "a disc or a circle is not the same turned over");
        BN_FUZZ_CHECK(ink <= InkAt(disc, (y * side) + x), "a circle has ink where the disc in its box has less");
      }
    }
  }
  return 0;
}
