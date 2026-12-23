#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <utility>
#include <vector>

// Builds fonts images (draw/font.h) in memory for tests, in the plainest way,
// from the description of the format. A face is its metrics and a list of
// glyphs, each with the code point it is for and its bitmap, one level of ink
// for each pixel. Nothing here shares code with the font builder or with the
// code that reads the image.
//
// A test specifies a face's kerning one pair of code points at a time. This
// builder puts no two glyphs in one class. Each character that is the first of
// some pair has its own class as a first glyph, in code-point order, and each
// character that is the second of some pair has its own class as a second
// glyph.
//
// A test specifies a face's ligatures by the characters that make them up. The
// glyph that stands for a ligature is the glyph of some character, or one of
// the face's extra glyphs, which belong to no character and come after all the
// others.

namespace bn::test {

struct ImageGlyph {
  std::uint16_t advance = 0;  // Quarters of a pixel.
  std::uint8_t width = 0;
  std::uint8_t height = 0;
  std::int8_t left = 0;
  std::int8_t top = 0;
  std::vector<std::uint8_t> ink;  // width * height levels, 0 to 3, row by row.
  // How far the glyph's sides moved to align its stems, in 64ths of a pixel.
  std::int8_t leftMoved = 0;
  std::int8_t rightMoved = 0;
};

// A glyph `width` by `height` with every pixel at `level`, which advances the
// pen `advance` quarters of a pixel.
inline ImageGlyph Block(std::uint16_t advance, std::uint8_t width, std::uint8_t height, std::uint8_t level = 3) {
  return {.advance = advance,
          .width = width,
          .height = height,
          .left = 0,
          .top = static_cast<std::int8_t>(height),
          .ink = std::vector<std::uint8_t>(std::size_t{width} * height, level),
          .leftMoved = 0,
          .rightMoved = 0};
}

// A glyph with nothing to draw, like a space, which advances the pen `advance`
// quarters of a pixel.
inline ImageGlyph Blank(std::uint16_t advance) {
  ImageGlyph glyph;
  glyph.advance = advance;
  return glyph;
}

// A ligature: the two or three characters whose glyphs it replaces, and the
// glyph drawn in their place. That glyph is the glyph of the character `glyph`,
// or, if `extra` is 0 or more, the face's extra glyph at that index.
struct ImageLigature {
  std::vector<std::uint32_t> letters;
  std::uint32_t glyph = 0;
  int extra = -1;
};

struct ImageFace {
  std::uint8_t role = 0;
  std::uint8_t style = 0;
  std::uint16_t size = 20;
  std::int16_t ascent = 16;
  std::int16_t descent = 5;
  std::uint16_t lineHeight = 24;
  std::uint16_t xHeight = 10;
  ImageGlyph missing = Block(40, 8, 12, 1);    // Glyph 0.
  std::map<std::uint32_t, ImageGlyph> glyphs;  // By code point.
  // How much further the second of two characters is placed after the first, in
  // quarters of a pixel. Both characters must have glyphs.
  std::map<std::pair<std::uint32_t, std::uint32_t>, std::int8_t> kerning;
  // Glyphs that belong to no character, numbered after the characters' glyphs,
  // and the ligatures, in the order in which the face tries them.
  std::vector<ImageGlyph> extras;
  std::vector<ImageLigature> ligatures;
};

// A face of `role` and `style` at `size`, with glyph 0 and no others.
inline ImageFace EmptyFace(std::uint8_t role, std::uint8_t style, std::uint16_t size = 20) {
  ImageFace face;
  face.role = role;
  face.style = style;
  face.size = size;
  return face;
}

// The offsets of the parts of a face that FontImageBytes() writes, for tests
// that corrupt them.
struct ImageFacePlaces {
  std::size_t record = 0;
  std::size_t ranges = 0;
  std::size_t rangeCount = 0;
  std::size_t glyphs = 0;
  std::size_t glyphCount = 0;
  std::size_t glyphBytes = 0;  // Each glyph's record: 14 with its moves, or 12.
  std::size_t pictures = 0;
  std::size_t pictureBytes = 0;
  std::size_t kerning = 0;  // The table, a byte for each of `kernFirsts` by `kernSeconds`.
  std::size_t kernFirsts = 0;
  std::size_t kernSeconds = 0;
  std::size_t ligatures = 0;  // The list, eight bytes for each of `ligatureCount`.
  std::size_t ligatureCount = 0;
};

inline void PutLe16(std::vector<std::uint8_t>& out, std::size_t at, std::uint32_t value) {
  out[at] = static_cast<std::uint8_t>(value);
  out[at + 1] = static_cast<std::uint8_t>(value >> 8U);
}

inline void PutLe32(std::vector<std::uint8_t>& out, std::size_t at, std::uint32_t value) {
  PutLe16(out, at, value & 0xFFFFU);
  PutLe16(out, at + 2, value >> 16U);
}

// A glyph's bitmap as bytes: two bits per pixel, the first pixel in the highest
// two bits.
inline std::vector<std::uint8_t> PackedInk(const std::vector<std::uint8_t>& ink) {
  std::vector<std::uint8_t> bytes(((ink.size() * 2) + 7) / 8, 0);
  for (std::size_t i = 0; i < ink.size(); ++i) {
    bytes[i / 4] = static_cast<std::uint8_t>(bytes[i / 4] | ((ink[i] & 3U) << (6U - ((i % 4) * 2))));
  }
  return bytes;
}

// Returns the fonts image of `faces`. If `places` is not null, fills it with
// the offsets at which it wrote each face's parts.
inline std::vector<std::uint8_t> FontImageBytes(const std::vector<ImageFace>& faces,
                                                std::vector<ImageFacePlaces>* places = nullptr) {
  constexpr std::size_t kHeader = 16;
  constexpr std::size_t kFace = 48;
  std::vector<std::uint8_t> out(kHeader + (faces.size() * kFace), 0);
  out[0] = 'B';
  out[1] = 'N';
  out[2] = 'F';
  out[3] = 'N';
  out[4] = 2;
  PutLe16(out, 6, static_cast<std::uint32_t>(faces.size()));
  if (places != nullptr) {
    places->clear();
  }
  for (std::size_t f = 0; f < faces.size(); ++f) {
    const ImageFace& face = faces[f];
    // The glyphs in order: 0, then by code point.
    std::vector<const ImageGlyph*> glyphs = {&face.missing};
    struct Range {
      std::uint32_t first;
      std::uint32_t count;
      std::uint32_t glyph;
    };
    std::vector<Range> ranges;
    std::map<std::uint32_t, std::uint32_t> numberOf;  // A character's glyph.
    for (const auto& [codePoint, glyph] : face.glyphs) {
      if (!ranges.empty() && ranges.back().first + ranges.back().count == codePoint) {
        ++ranges.back().count;
      } else {
        ranges.push_back({codePoint, 1, static_cast<std::uint32_t>(glyphs.size())});
      }
      numberOf[codePoint] = static_cast<std::uint32_t>(glyphs.size());
      glyphs.push_back(&glyph);
    }
    const std::size_t firstExtra = glyphs.size();
    for (const ImageGlyph& extra : face.extras) {
      glyphs.push_back(&extra);
    }
    ImageFacePlaces put;
    put.record = kHeader + (f * kFace);
    put.ranges = out.size();
    put.rangeCount = ranges.size();
    for (const Range& range : ranges) {
      const std::size_t at = out.size();
      out.resize(at + 12, 0);
      PutLe32(out, at, range.first);
      PutLe32(out, at + 4, range.count);
      PutLe32(out, at + 8, range.glyph);
    }
    // Kerning: a class for each character that is the first of a pair, and one
    // for each character that is the second, numbered from 1 in code-point
    // order.
    std::map<std::uint32_t, std::uint8_t> firstClass;
    std::map<std::uint32_t, std::uint8_t> secondClass;
    for (const auto& [pair, quarters] : face.kerning) {
      firstClass[pair.first] = 0;
      secondClass[pair.second] = 0;
    }
    std::uint8_t next = 0;
    for (auto& [codePoint, kernClass] : firstClass) {
      kernClass = ++next;
    }
    next = 0;
    for (auto& [codePoint, kernClass] : secondClass) {
      kernClass = ++next;
    }
    // Records of 14 bytes, which include each glyph's moves, if any glyph has
    // moves, and of 12 bytes if none has.
    const bool moves = std::ranges::any_of(
        glyphs, [](const ImageGlyph* glyph) { return glyph->leftMoved != 0 || glyph->rightMoved != 0; });
    put.glyphBytes = moves ? 14 : 12;
    put.glyphs = out.size();
    put.glyphCount = glyphs.size();
    out.resize(put.glyphs + (glyphs.size() * put.glyphBytes), 0);
    std::size_t numbered = 1;
    for (const auto& [codePoint, glyph] : face.glyphs) {
      const std::size_t at = put.glyphs + (numbered * put.glyphBytes);
      out[at + 6] = firstClass.contains(codePoint) ? firstClass[codePoint] : 0;
      out[at + 7] = secondClass.contains(codePoint) ? secondClass[codePoint] : 0;
      ++numbered;
    }
    put.kerning = out.size();
    put.kernFirsts = firstClass.size();
    put.kernSeconds = secondClass.size();
    out.resize(put.kerning + (put.kernFirsts * put.kernSeconds), 0);
    for (const auto& [pair, quarters] : face.kerning) {
      out[put.kerning + ((firstClass[pair.first] - 1U) * put.kernSeconds) + (secondClass[pair.second] - 1U)] =
          static_cast<std::uint8_t>(quarters);
    }
    // The ligatures, after the kerning: the glyphs of the letters, 0 for a
    // third letter that the ligature lacks, and the glyph that stands for them.
    put.ligatures = out.size();
    put.ligatureCount = face.ligatures.size();
    for (const ImageLigature& ligature : face.ligatures) {
      const std::size_t at = out.size();
      out.resize(at + 8, 0);
      for (std::size_t letter = 0; letter < ligature.letters.size() && letter < 3; ++letter) {
        PutLe16(out, at + (2 * letter), numberOf[ligature.letters[letter]]);
      }
      PutLe16(out, at + 6,
              ligature.extra >= 0 ? static_cast<std::uint32_t>(firstExtra + static_cast<std::size_t>(ligature.extra))
                                  : numberOf[ligature.glyph]);
    }
    std::vector<std::uint8_t> pictures;
    for (std::size_t g = 0; g < glyphs.size(); ++g) {
      const ImageGlyph& glyph = *glyphs[g];
      const std::size_t at = put.glyphs + (g * put.glyphBytes);
      PutLe16(out, at, glyph.advance);
      out[at + 2] = glyph.width;
      out[at + 3] = glyph.height;
      out[at + 4] = static_cast<std::uint8_t>(glyph.left);
      out[at + 5] = static_cast<std::uint8_t>(glyph.top);
      PutLe32(out, at + 8, static_cast<std::uint32_t>(pictures.size()));
      if (moves) {
        out[at + 12] = static_cast<std::uint8_t>(glyph.leftMoved);
        out[at + 13] = static_cast<std::uint8_t>(glyph.rightMoved);
      }
      const std::vector<std::uint8_t> packed = PackedInk(glyph.ink);
      pictures.insert(pictures.end(), packed.begin(), packed.end());
    }
    put.pictures = out.size();
    put.pictureBytes = pictures.size();
    out.insert(out.end(), pictures.begin(), pictures.end());

    out[put.record] = face.role;
    out[put.record + 1] = face.style;
    PutLe16(out, put.record + 2, face.size);
    PutLe16(out, put.record + 4, static_cast<std::uint16_t>(face.ascent));
    PutLe16(out, put.record + 6, static_cast<std::uint16_t>(face.descent));
    PutLe16(out, put.record + 8, face.lineHeight);
    PutLe16(out, put.record + 10, face.xHeight);
    PutLe32(out, put.record + 12, static_cast<std::uint32_t>(put.rangeCount));
    PutLe32(out, put.record + 16, static_cast<std::uint32_t>(put.ranges));
    PutLe32(out, put.record + 20, static_cast<std::uint32_t>(put.glyphCount));
    PutLe32(out, put.record + 24, static_cast<std::uint32_t>(put.glyphs));
    PutLe32(out, put.record + 28, static_cast<std::uint32_t>(put.pictures));
    PutLe32(out, put.record + 32, static_cast<std::uint32_t>(put.pictureBytes));
    if (put.kernFirsts * put.kernSeconds > 0) {
      PutLe32(out, put.record + 36, static_cast<std::uint32_t>(put.kerning));
      out[put.record + 40] = static_cast<std::uint8_t>(put.kernFirsts);
      out[put.record + 41] = static_cast<std::uint8_t>(put.kernSeconds);
    }
    if (put.ligatureCount > 0) {
      out[put.record + 42] = static_cast<std::uint8_t>(put.ligatureCount);
      PutLe32(out, put.record + 44, static_cast<std::uint32_t>(put.ligatures));
    }
    out[put.record + 43] = moves ? 1 : 0;
    if (places != nullptr) {
      places->push_back(put);
    }
  }
  PutLe32(out, 8, static_cast<std::uint32_t>(out.size()));
  return out;
}

// Where a face's font draws its underline and strike-out, as a record of lines
// stores them.
struct ImageLines {
  std::int16_t underline = -3;
  std::uint16_t underlineThickness = 2;
  std::int16_t strikeout = 8;
  std::uint16_t strikeoutThickness = 2;
};

// Returns `image`, which FontImageBytes() built and WithOutlines()
// (outline_image.h) may have extended, with these records of lines added,
// however many there are and whatever the faces. It inserts the records after
// the records of faces and of outline faces, counts them in the header, and
// moves everything after them on by the records' size, along with the offsets
// that point there. A test may also supply the layout checksum that follows
// the lines.
inline std::vector<std::uint8_t> WithLines(std::vector<std::uint8_t> image, const std::vector<ImageLines>& lines,
                                           std::optional<std::uint32_t> checksum = std::nullopt,
                                           std::span<const std::uint8_t> families = {}) {
  constexpr std::size_t kHeader = 16;
  constexpr std::size_t kFace = 48;
  constexpr std::size_t kOutlineFace = 36;
  constexpr std::size_t kLines = 8;
  const std::size_t faces = image[6] | (std::size_t{image[7]} << 8U);
  const std::size_t outlines = image[12] | (std::size_t{image[13]} << 8U);
  const std::size_t records = kHeader + (faces * kFace) + (outlines * kOutlineFace);
  const std::size_t moved = lines.size() * kLines + (checksum ? 4U + families.size() : 0U);
  image.insert(image.begin() + static_cast<std::ptrdiff_t>(records), moved, 0);
  const auto get32 = [&image](std::size_t at) {
    return std::uint32_t{image[at]} | (std::uint32_t{image[at + 1]} << 8U) | (std::uint32_t{image[at + 2]} << 16U) |
           (std::uint32_t{image[at + 3]} << 24U);
  };
  const auto moveOn = [&](std::size_t at) { PutLe32(image, at, get32(at) + static_cast<std::uint32_t>(moved)); };
  for (std::size_t f = 0; f < faces; ++f) {
    for (const std::size_t field : {16U, 24U, 28U, 36U, 44U}) {
      moveOn(kHeader + (f * kFace) + field);
    }
  }
  for (std::size_t f = 0; f < outlines; ++f) {
    for (const std::size_t field : {16U, 24U, 28U}) {
      moveOn(kHeader + (faces * kFace) + (f * kOutlineFace) + field);
    }
  }
  for (std::size_t i = 0; i < lines.size(); ++i) {
    const std::size_t at = records + (i * kLines);
    PutLe16(image, at, static_cast<std::uint16_t>(lines[i].underline));
    PutLe16(image, at + 2, lines[i].underlineThickness);
    PutLe16(image, at + 4, static_cast<std::uint16_t>(lines[i].strikeout));
    PutLe16(image, at + 6, lines[i].strikeoutThickness);
  }
  if (checksum) {
    image[5] = 1;
    const auto at = records + lines.size() * kLines;
    PutLe32(image, at, *checksum);
    if (!families.empty()) {
      const auto count = (families.size() - faces - outlines) / 48;
      image[5] = static_cast<std::uint8_t>(3U | (count << 2U));
      std::ranges::copy(families, image.begin() + static_cast<std::ptrdiff_t>(at + 4));
    }
  }
  PutLe16(image, 14, static_cast<std::uint32_t>(lines.size()));
  PutLe32(image, 8, static_cast<std::uint32_t>(image.size()));
  return image;
}

}  // namespace bn::test
