// The fuzz target for the code that reads the fonts image (draw/font.h).
//
// The input:
//
//   byte 0        bit 0: the target writes the image's actual length into the
//                 image's length field, so that the tables near the end are
//                 inside the stated length
//                 bit 1: the map through which the target opens the image again
//                 has room for only part of the image: one eighth, plus as many
//                 eighths as bits 2 to 4 specify
//   bytes 1 to 8  four code points to look up in each face, two bytes each
//   the rest      a fonts image, or bytes that look like one
//
// The target decodes the image's bytes with its own code, and compares the
// result with what FontImage returns. It checks that:
//
//   - opening the same bytes twice produces the same result, and an image that
//     Open() rejects has no faces;
//   - a raster face has one of the five roles and one of the four styles, and
//     Find() finds it by its own family, style, and size;
//   - an image has records of lines (underlines and strikeouts) for all of its
//     faces or for none. A face's lines are what its record holds, or all zero
//     if the image has no such records;
//   - the nearest face to each style, in a face's family and size, has the
//     first style that the image has among the style itself, the style's bold
//     bit alone, its italic bit alone, and regular;
//   - finding a glyph takes no more steps than a binary search of the face's
//     ranges, and never more than Face::kMostSteps;
//   - a glyph that a face returns has a bitmap of the size that its width and
//     height require, wholly inside the image, and the glyph's number
//     identifies the same glyph;
//   - if a face's ranges are in order and do not overlap, as the layout
//     requires, a code point has a glyph exactly when a linear search of the
//     ranges finds one, and that glyph is what the image's bytes encode;
//   - a glyph has the kerning classes that its record holds, and its face's
//     number. The face kerns every two of the glyphs found in it by the amount
//     that the image's bytes encode. The amount is 0 if either glyph has class
//     0 or a class that the face's table does not have. A face never kerns a
//     glyph that has another face's number;
//   - for every two and three glyphs found in a face, the face forms the
//     ligature of the first entry in its list that matches them, and none if
//     that entry's glyph cannot be read. The bitmap of the ligature's glyph is
//     inside the image, like any other glyph's. A face forms no ligature with
//     a glyph that has another face's number.
//
// It opens the image again through a map (core/byte_map.h), and checks that:
//
//   - an image that opens as a span also opens through the map, unless the map
//     has no room for the image's head: its header, its records of faces and
//     lines, its checksum, and its family table. An open image keeps only its
//     head mapped;
//   - a face has the same metrics and lines as in the span, and no glyph until
//     FontImage holds it;
//   - FontImage holds a face exactly when the map has room for the face's
//     stretch of the image, which runs from the start of the face's first table
//     to the end of its last, including its kerning and ligatures. FontImage
//     maps only that stretch for the face;
//   - a held face returns the same glyphs, bitmaps, kerning, and ligatures as
//     in the span;
//   - a released face has no glyphs, and nothing is still mapped after the
//     image is destroyed.
//
// For an outline face, it checks that:
//
//   - the face has one of the four reading roles and one of the four styles,
//     has a nonzero number of units to the em, and reports what its record
//     holds, and FindOutlines() finds it by its family and style;
//   - a glyph that the face returns has a number that the face has, the advance
//     that its record holds, and an outline of the length that its record
//     states. The outline is inside the face's own part of the image;
//   - OutlineReader can read the outline's bytes, whatever they are. The target
//     `outline` checks that reader further;
//   - through a map, the face has the same metrics, no glyph until FontImage
//     holds it, and then the same glyphs as in the span.
//
// The image is in memory of exactly its size, so the sanitizer detects a read
// outside it. Each stretch that the map returns is a copy of exactly the
// stretch's size, which the map frees when FontImage releases the face. So the
// sanitizer also detects a read outside a face's stretch, or after its release.

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

#include "byte_map_fakes.h"
#include "draw/font.h"
#include "draw/outline.h"
#include "fuzz_support.h"

namespace {

using bn::draw::Face;
using bn::draw::FontImage;
using bn::draw::FontStatus;
using bn::draw::Glyph;
using bn::draw::OutlineFace;
using bn::draw::OutlineGlyph;

using Bytes = std::vector<std::uint8_t>;

constexpr std::size_t kHeaderBytes = 16;
constexpr std::size_t kFaceBytes = 48;
constexpr std::size_t kOutlineFaceBytes = 36;
constexpr std::size_t kOutlineGlyphBytes = 8;
constexpr std::size_t kLinesBytes = 8;
constexpr std::size_t kRangeBytes = 12;
// Returns the size of a glyph's record in the face whose record is at `record`:
// 14 bytes if the face records how far `bn-font` moved each glyph's sides, and
// otherwise 12.
std::size_t GlyphBytes(const std::vector<std::uint8_t>& image, std::size_t record) {
  return image[record + 43] != 0 ? 14 : 12;
}
// How many faces of each kind the target checks. An image may have up to
// FontImage::kMostFaces, all made of the same few bytes.
constexpr std::size_t kFacesTried = 12;

std::uint32_t Get16(const Bytes& from, std::size_t at) {
  return std::uint32_t{from[at]} | (std::uint32_t{from[at + 1]} << 8U);
}

std::uint32_t Get32(const Bytes& from, std::size_t at) { return Get16(from, at) | (Get16(from, at + 2) << 16U); }

struct Range {
  std::uint32_t first = 0;
  std::uint32_t count = 0;
  std::uint32_t glyph = 0;
};

// Returns a face's ranges, as this target decodes them. Open() has checked that
// they lie inside the image.
std::vector<Range> RangesOf(const Bytes& image, std::size_t record) {
  const std::size_t count = Get32(image, record + 12);
  const std::size_t at = Get32(image, record + 16);
  std::vector<Range> ranges;
  for (std::size_t i = 0; i < count; ++i) {
    const std::size_t range = at + (i * kRangeBytes);
    ranges.push_back({Get32(image, range), Get32(image, range + 4), Get32(image, range + 8)});
  }
  return ranges;
}

// Returns whether the ranges are as the layout requires: in order, without
// overlaps, not empty, and within 32 bits.
bool InOrder(const std::vector<Range>& ranges) {
  std::uint64_t free = 0;  // The first code point after the previous range.
  for (const Range& range : ranges) {
    if (range.count == 0 || range.first < free) {
      return false;
    }
    free = std::uint64_t{range.first} + range.count;
    if (free > std::uint64_t{1} << 32U) {
      return false;
    }
  }
  return true;
}

void CheckGlyph(const Bytes& image, const Face& face, const Glyph& glyph) {
  BN_FUZZ_CHECK(glyph.index < face.Glyphs(), "a glyph was given that the face does not have");
  BN_FUZZ_CHECK(glyph.picture.size() == bn::draw::PictureBytes(glyph.width, glyph.height),
                "a picture is not the size its width and height make");
  if (!glyph.picture.empty()) {
    BN_FUZZ_CHECK(glyph.picture.data() >= image.data() &&
                      glyph.picture.data() + glyph.picture.size() <= image.data() + image.size(),
                  "a picture lies outside the image");
  }
  std::uint32_t ink = 0;
  for (std::uint32_t y = 0; y < glyph.height; ++y) {
    for (std::uint32_t x = 0; x < glyph.width; ++x) {
      ink += glyph.Ink(x, y);
    }
  }
  BN_FUZZ_CHECK(ink <= 3U * glyph.width * glyph.height, "a pixel has more ink than there is");
  Glyph again;
  BN_FUZZ_CHECK(face.GlyphAt(glyph.index, again), "a glyph that was found is not the one its number gives");
  BN_FUZZ_CHECK(again.advance == glyph.advance && again.width == glyph.width && again.height == glyph.height &&
                    again.left == glyph.left && again.top == glyph.top &&
                    again.picture.data() == glyph.picture.data() && again.leftMoved == glyph.leftMoved &&
                    again.rightMoved == glyph.rightMoved,
                "a glyph that was found is not the one its number gives");
}

// Returns whether the image's bytes, as this target decodes them, encode a
// readable glyph `index` in the face at `record`. If they do and `glyph` is not
// null, checks that `glyph` is that glyph.
bool PlainGlyph(const Bytes& image, std::size_t record, std::uint64_t index, const Glyph* glyph) {
  if (index >= Get32(image, record + 20)) {
    return false;
  }
  const std::size_t each = GlyphBytes(image, record);
  const std::size_t at = Get32(image, record + 24) + (static_cast<std::size_t>(index) * each);
  const std::uint64_t picture = Get32(image, at + 8);
  const std::uint64_t bytes = bn::draw::PictureBytes(image[at + 2], image[at + 3]);
  if (picture + bytes > Get32(image, record + 32)) {
    return false;
  }
  if (glyph != nullptr) {
    BN_FUZZ_CHECK(glyph->index == index && glyph->advance == Get16(image, at) && glyph->width == image[at + 2] &&
                      glyph->height == image[at + 3] && glyph->left == static_cast<std::int8_t>(image[at + 4]) &&
                      glyph->top == static_cast<std::int8_t>(image[at + 5]) &&
                      glyph->leftMoved == (each == 14 ? static_cast<std::int8_t>(image[at + 12]) : 0) &&
                      glyph->rightMoved == (each == 14 ? static_cast<std::int8_t>(image[at + 13]) : 0),
                  "a glyph is not what the image's bytes say");
    if (bytes > 0) {
      BN_FUZZ_CHECK(glyph->picture.data() == image.data() + Get32(image, record + 28) + picture,
                    "a picture is not where the image's bytes say");
    }
    // The bitmap has two bits per pixel, with the first pixel in the highest
    // bits.
    const std::size_t pictureAt = Get32(image, record + 28) + static_cast<std::size_t>(picture);
    for (std::uint32_t pixel = 0; pixel < std::uint32_t{glyph->width} * glyph->height; ++pixel) {
      const std::uint32_t ink = (std::uint32_t{image[pictureAt + (pixel / 4)]} >> (6U - ((pixel % 4) * 2))) & 3U;
      BN_FUZZ_CHECK(glyph->Ink(pixel % glyph->width, pixel / glyph->width) == ink,
                    "a pixel's ink is not what the image's bytes say");
    }
  }
  return true;
}

// Returns the kerning that the image's bytes, as this target decodes them,
// encode for glyph `second` of the face at `record` after its glyph `first`.
// The face must have both glyphs.
int PlainKerning(const Bytes& image, std::size_t record, std::uint32_t first, std::uint32_t second) {
  const std::size_t glyphs = Get32(image, record + 24);
  const unsigned firsts = image[record + 40];
  const unsigned seconds = image[record + 41];
  const unsigned row = image[glyphs + (std::size_t{first} * GlyphBytes(image, record)) + 6];
  const unsigned column = image[glyphs + (std::size_t{second} * GlyphBytes(image, record)) + 7];
  if (row == 0 || row > firsts || column == 0 || column > seconds) {
    return 0;
  }
  return static_cast<std::int8_t>(image[Get32(image, record + 36) + (std::size_t{row - 1} * seconds) + (column - 1)]);
}

// The most glyphs of a face that this target kerns with one another and joins
// into ligatures.
constexpr std::size_t kGlyphsKerned = 12;

constexpr std::size_t kLigatureBytes = 8;

// Checks that the face kerns every two of its own `glyphs` as the image's bytes
// encode, and kerns no glyph that has another face's number.
void CheckKerning(const Bytes& image, const Face& face, std::size_t number, const std::vector<Glyph>& glyphs) {
  const std::size_t record = kHeaderBytes + (number * kFaceBytes);
  BN_FUZZ_CHECK(face.KernFirsts() == image[record + 40] && face.KernSeconds() == image[record + 41] &&
                    face.KerningBytes() == std::size_t{image[record + 40]} * image[record + 41],
                "a face's classes for kerning are not the image's");
  const std::size_t records = Get32(image, record + 24);
  for (const Glyph& first : glyphs) {
    BN_FUZZ_CHECK(first.face == number &&
                      first.kernFirst == image[records + (std::size_t{first.index} * GlyphBytes(image, record)) + 6] &&
                      first.kernSecond == image[records + (std::size_t{first.index} * GlyphBytes(image, record)) + 7],
                  "a glyph's classes for kerning, or its face, are not what the image's bytes say");
    for (const Glyph& second : glyphs) {
      BN_FUZZ_CHECK(face.Kern(first, second) == PlainKerning(image, record, first.index, second.index),
                    "two glyphs are not kerned by what the image's bytes say");
      Glyph stranger = second;
      stranger.face = static_cast<std::uint16_t>(second.face + 1U);
      BN_FUZZ_CHECK(face.Kern(first, stranger) == 0 && face.Kern(stranger, second) == 0,
                    "a glyph of another face is kerned");
    }
  }
}

// Finds the ligature that the image's bytes, as this target decodes them,
// encode for the glyphs `first`, `second`, and, if `withThird`, `third` of the
// face at `record`. Returns how many glyphs the ligature replaces, and stores
// the number of its glyph in `stands`. Returns 0 if there is no ligature.
std::size_t PlainLigature(const Bytes& image, std::size_t record, std::uint32_t first, std::uint32_t second,
                          bool withThird, std::uint32_t third, std::uint32_t& stands) {
  const std::size_t count = image[record + 42];
  const std::size_t list = Get32(image, record + 44);
  for (std::size_t i = 0; i < count; ++i) {
    const std::size_t at = list + (i * kLigatureBytes);
    const std::uint32_t wantsThird = Get16(image, at + 4);
    if (Get16(image, at) != first || Get16(image, at + 2) != second ||
        (wantsThird != 0 && (!withThird || wantsThird != third))) {
      continue;
    }
    // The first entry that matches determines the result, even if its glyph
    // cannot be read.
    stands = Get16(image, at + 6);
    if (!PlainGlyph(image, record, stands, nullptr)) {
      return 0;
    }
    return wantsThird != 0 ? 3 : 2;
  }
  return 0;
}

// Checks that the face forms, from every two and three of its own `glyphs`, the
// ligature that the image's bytes encode, and forms none with a glyph that has
// another face's number.
void CheckLigatures(const Bytes& image, const Face& face, std::size_t number, const std::vector<Glyph>& glyphs) {
  const std::size_t record = kHeaderBytes + (number * kFaceBytes);
  BN_FUZZ_CHECK(face.Ligatures() == image[record + 42], "a face's ligatures are not as many as the image says");
  // One bit for each glyph that begins a ligature, by its number modulo 64, as
  // LigatureFirsts() returns them.
  std::uint64_t firsts = 0;
  for (std::size_t i = 0; i < image[record + 42]; ++i) {
    firsts |= std::uint64_t{1} << (Get16(image, Get32(image, record + 44) + (i * kLigatureBytes)) % 64U);
  }
  BN_FUZZ_CHECK(face.LigatureFirsts() == firsts, "the glyphs that begin a ligature are not marked as the image says");
  for (const Glyph& first : glyphs) {
    for (const Glyph& second : glyphs) {
      const std::array<Glyph, 2> two = {first, second};
      Glyph ligature;
      std::uint32_t stands = 0;
      std::size_t wanted = PlainLigature(image, record, first.index, second.index, false, 0, stands);
      std::size_t made = face.Ligature(two, ligature);
      BN_FUZZ_CHECK(made == wanted && (made == 0 || ligature.index == stands),
                    "two glyphs are not joined as the image's bytes say");
      if (made != 0) {
        CheckGlyph(image, face, ligature);
      }
      Glyph stranger = second;
      stranger.face = static_cast<std::uint16_t>(second.face + 1U);
      const std::array<Glyph, 2> strange = {first, stranger};
      const std::array<Glyph, 2> stranged = {stranger, second};
      BN_FUZZ_CHECK(face.Ligature(strange, ligature) == 0 && face.Ligature(stranged, ligature) == 0,
                    "a glyph of another face is joined");
      for (const Glyph& third : glyphs) {
        const std::array<Glyph, 3> three = {first, second, third};
        wanted = PlainLigature(image, record, first.index, second.index, true, third.index, stands);
        made = face.Ligature(three, ligature);
        BN_FUZZ_CHECK(made == wanted && (made == 0 || ligature.index == stands),
                      "three glyphs are not joined as the image's bytes say");
      }
    }
  }
  const std::array<Glyph, 1> one = {glyphs.empty() ? Glyph{} : glyphs[0]};
  Glyph none;
  BN_FUZZ_CHECK(face.Ligature(one, none) == 0, "one glyph is joined");
}

std::uint8_t FamilyOf(const Bytes& image, const FontImage& fonts, std::size_t index) {
  if ((image[5] & 2U) == 0) {
    return 0;
  }
  const auto at = kHeaderBytes + fonts.Faces() * kFaceBytes + fonts.OutlineFaces() * kOutlineFaceBytes +
                  (fonts.HasLines() ? fonts.Faces() * kLinesBytes : 0) + 4;
  return image[at + index];
}

void CheckFace(const Bytes& image, const FontImage& fonts, std::size_t number, std::span<const std::uint32_t> asked) {
  const Face face = fonts.FaceAt(number);
  BN_FUZZ_CHECK(face.Valid(), "a face the image has is not one");
  const std::size_t record = kHeaderBytes + (number * kFaceBytes);
  BN_FUZZ_CHECK(face.Role() <= bn::draw::FaceRole::kUi && face.Style() <= 3,
                "a raster face has an unknown role or style");
  BN_FUZZ_CHECK(face.Size() == Get16(image, record + 2) && face.LineHeight() == Get16(image, record + 8) &&
                    face.XHeight() == Get16(image, record + 10) && face.Glyphs() == Get32(image, record + 20),
                "a face's numbers are not the image's");
  static_cast<void>(face.Ascent());
  static_cast<void>(face.Descent());

  // The records of lines follow the records of the outline faces.
  const bn::draw::FaceLines lines = fonts.Lines(face);
  if (fonts.HasLines()) {
    const std::size_t at = kHeaderBytes + (fonts.Faces() * kFaceBytes) + (fonts.OutlineFaces() * kOutlineFaceBytes) +
                           (number * kLinesBytes);
    BN_FUZZ_CHECK(lines.underline == static_cast<std::int16_t>(Get16(image, at)) &&
                      lines.underlineThickness == Get16(image, at + 2) &&
                      lines.strikeout == static_cast<std::int16_t>(Get16(image, at + 4)) &&
                      lines.strikeoutThickness == Get16(image, at + 6),
                  "a face's lines are not what the image says");
  } else {
    BN_FUZZ_CHECK(
        lines.underline == 0 && lines.underlineThickness == 0 && lines.strikeout == 0 && lines.strikeoutThickness == 0,
        "a face of an image with no lines has some");
  }

  const bn::draw::FontCatalog catalog(fonts);
  const bn::draw::FamilyId family{face.Role(), FamilyOf(image, fonts, number)};
  const Face found = catalog.Find({family, face.Style()}, face.Size());
  BN_FUZZ_CHECK(
      found.Valid() && found.Role() == face.Role() && found.Style() == face.Style() && found.Size() == face.Size(),
      "a face is not found by its role, style and size");
  BN_FUZZ_CHECK(catalog.Nearest({family, face.Style()}, face.Size()).Valid(), "a face is not the nearest to itself");
  // Finds the nearest face to each style by walking the faces.
  for (std::uint8_t style = 0; style <= 3; ++style) {
    const std::array<std::uint8_t, 4> order = {style, static_cast<std::uint8_t>(style & 1U),
                                               static_cast<std::uint8_t>(style & 2U), 0};
    int wanted = -1;
    for (const std::uint8_t tried : order) {
      for (std::size_t other = 0; other < fonts.Faces() && wanted < 0; ++other) {
        const std::size_t at = kHeaderBytes + (other * kFaceBytes);
        if (image[at] == std::to_underlying(face.Role()) && image[at + 1] == tried &&
            FamilyOf(image, fonts, other) == family.number && Get16(image, at + 2) == face.Size()) {
          wanted = tried;
        }
      }
    }
    const Face nearest = catalog.Nearest({family, style}, face.Size());
    BN_FUZZ_CHECK(nearest.Valid() == (wanted >= 0), "a nearest face is given, or is not, against what the faces are");
    BN_FUZZ_CHECK(!nearest.Valid() ||
                      (nearest.Style() == wanted && nearest.Role() == face.Role() && nearest.Size() == face.Size()),
                  "the nearest face is not of the first style the image has of those the style gives way to");
  }

  const std::vector<Range> ranges = RangesOf(image, record);
  const bool inOrder = InOrder(ranges);
  const auto mostSteps = static_cast<std::uint32_t>(std::bit_width(ranges.size()));

  // The code points from the input, and the code points at the edges of each
  // range.
  std::vector<std::uint32_t> codePoints(asked.begin(), asked.end());
  for (const Range& range : ranges) {
    codePoints.push_back(range.first);
    codePoints.push_back(range.first - 1);
    codePoints.push_back(range.first + range.count - 1);
    codePoints.push_back(range.first + range.count);
  }
  std::vector<Glyph> foundGlyphs;
  foundGlyphs.reserve(kGlyphsKerned);
  for (const std::uint32_t codePoint : codePoints) {
    Glyph glyph;
    const bool has = face.Find(codePoint, glyph);
    BN_FUZZ_CHECK(face.LastSteps() <= mostSteps, "finding a glyph took more steps than halving does");
    BN_FUZZ_CHECK((face.LastSteps() == 0) == ranges.empty(), "the steps of finding a glyph are not counted");
    BN_FUZZ_CHECK(face.LastSteps() <= Face::kMostSteps, "finding a glyph took more steps than it says it may");
    if (has) {
      CheckGlyph(image, face, glyph);
      if (foundGlyphs.size() < kGlyphsKerned) {
        foundGlyphs.push_back(glyph);
      }
    }
    if (!inOrder) {
      continue;
    }
    // A linear search of the ranges.
    bool wanted = false;
    for (const Range& range : ranges) {
      if (codePoint >= range.first && codePoint - range.first < range.count) {
        wanted =
            PlainGlyph(image, record, std::uint64_t{range.glyph} + (codePoint - range.first), has ? &glyph : nullptr);
        break;
      }
    }
    BN_FUZZ_CHECK(has == wanted, "a code point has a glyph, or has none, against what its ranges say");
  }

  // Look up glyphs by number: the first, the last, the number after the last,
  // and the middle one.
  for (const std::uint32_t index : {std::uint32_t{0}, face.Glyphs() - 1, face.Glyphs(), face.Glyphs() / 2}) {
    Glyph glyph;
    const bool has = face.GlyphAt(index, glyph);
    BN_FUZZ_CHECK(has == PlainGlyph(image, record, index, has ? &glyph : nullptr),
                  "a glyph is given by its number, or is not, against what the image's bytes say");
    if (has) {
      CheckGlyph(image, face, glyph);
    }
  }
  Glyph missing;
  Glyph first;
  BN_FUZZ_CHECK(face.Missing(missing) == face.GlyphAt(0, first), "the glyph for what a face lacks is not glyph 0");
  CheckKerning(image, face, number, foundGlyphs);
  CheckLigatures(image, face, number, foundGlyphs);
}

bool SameGlyph(const Glyph& one, const Glyph& other) {
  return one.index == other.index && one.advance == other.advance && one.width == other.width &&
         one.height == other.height && one.left == other.left && one.top == other.top &&
         one.pictureAt == other.pictureAt && std::ranges::equal(one.picture, other.picture) &&
         one.kernFirst == other.kernFirst && one.kernSecond == other.kernSecond && one.face == other.face &&
         one.leftMoved == other.leftMoved && one.rightMoved == other.rightMoved;
}

// Receives an outline and ignores it.
class Nowhere final : public bn::draw::PathSink {
 public:
  void MoveTo(bn::draw::Point /*to*/) noexcept override {}
  void LineTo(bn::draw::Point /*to*/) noexcept override {}
  void QuadTo(bn::draw::Point /*control*/, bn::draw::Point /*to*/) noexcept override {}
  void CubicTo(bn::draw::Point /*control1*/, bn::draw::Point /*control2*/, bn::draw::Point /*to*/) noexcept override {}
  void ArcTo(bn::draw::Fixed /*radiusX*/, bn::draw::Fixed /*radiusY*/, bn::draw::Angle /*turn*/, bool /*largeArc*/,
             bool /*sweep*/, bn::draw::Point /*to*/) noexcept override {}
  void Close() noexcept override {}
};

// Checks an outline face of an image opened as a span: its metrics against the
// image's bytes, as this target decodes them, and each glyph that it returns.
void CheckOutlines(const Bytes& image, const FontImage& fonts, std::size_t number,
                   std::span<const std::uint32_t> asked) {
  const OutlineFace face = fonts.OutlinesAt(number);
  const std::size_t record = kHeaderBytes + (fonts.Faces() * kFaceBytes) + (number * kOutlineFaceBytes);
  BN_FUZZ_CHECK(face.Valid() && face.Held(), "a face of outlines of an image opened whole is not held");
  BN_FUZZ_CHECK(face.Role() <= bn::draw::FaceRole::kFallback && face.Style() <= 3 && face.Units() != 0,
                "a face of outlines of no role, of no style, or with no units to the em");
  BN_FUZZ_CHECK(std::uint32_t{std::to_underlying(face.Role())} == image[record] && face.Style() == image[record + 1] &&
                    face.Units() == Get16(image, record + 2) && face.CapHeight() == Get16(image, record + 8) &&
                    face.XHeight() == Get16(image, record + 10) && face.Glyphs() == Get32(image, record + 20),
                "a face of outlines says other than its record");
  const bn::draw::FontCatalog catalog(fonts);
  const bn::draw::FaceId id{{face.Role(), FamilyOf(image, fonts, fonts.Faces() + number)}, face.Style()};
  const OutlineFace found = catalog.FindOutlines(id);
  BN_FUZZ_CHECK(found.Valid() && found.Role() == face.Role() && found.Style() == face.Style(),
                "a face of outlines is not found by its own role and style");
  BN_FUZZ_CHECK(catalog.NearestOutlines(id).Valid(), "nothing is nearest to a face that is there");
  const std::uint32_t outlinesAt = Get32(image, record + 28);
  const std::uint32_t outlineBytes = Get32(image, record + 32);
  const auto check = [&](const OutlineGlyph& glyph) {
    BN_FUZZ_CHECK(glyph.index < face.Glyphs(), "a glyph of a number the face has not");
    const std::size_t at = Get32(image, record + 24) + (std::size_t{glyph.index} * kOutlineGlyphBytes);
    BN_FUZZ_CHECK(glyph.advance == Get16(image, at) && glyph.outline.size() == Get16(image, at + 2),
                  "a glyph of a face of outlines says other than its record");
    // The outline must be inside the face's own outlines, and so inside the
    // image.
    const std::uint32_t begins = Get32(image, at + 4);
    BN_FUZZ_CHECK(std::uint64_t{begins} + glyph.outline.size() <= outlineBytes, "an outline past the face's outlines");
    BN_FUZZ_CHECK(glyph.outline.empty() || glyph.outline.data() == image.data() + outlinesAt + begins,
                  "an outline that is not where its record says");
    OutlineGlyph again;
    BN_FUZZ_CHECK(face.GlyphAt(glyph.index, again) && again.advance == glyph.advance &&
                      again.outline.data() == glyph.outline.data() && again.outline.size() == glyph.outline.size(),
                  "a glyph is not the glyph its number gives");
    // OutlineReader must accept any bytes without harm.
    bn::draw::OutlineBox box;
    std::uint32_t points = 0;
    Nowhere nowhere;
    const bool counted = bn::draw::OutlineReader::Measure(glyph.outline, box, points);
    BN_FUZZ_CHECK(counted || !bn::draw::OutlineReader::Tell(glyph.outline, nowhere),
                  "an outline whose points cannot be counted was told to its end");
  };
  for (const std::uint32_t codePoint : asked) {
    OutlineGlyph glyph;
    const bool has = face.Find(codePoint, glyph);
    BN_FUZZ_CHECK(face.LastSteps() <= OutlineFace::kMostSteps, "finding a glyph took more steps than it may");
    if (has) {
      check(glyph);
    }
  }
  OutlineGlyph first;
  if (face.GlyphAt(0, first)) {
    check(first);
  }
  OutlineGlyph past;
  BN_FUZZ_CHECK(!face.GlyphAt(face.Glyphs(), past), "a glyph past the last");
}

// Checks the outline faces of the same image, opened through a map, against
// those of `whole`.
void CheckOutlinesThroughAMap(FontImage& fonts, const bn::test::CopyingByteMap& map, const FontImage& whole,
                              std::span<const std::uint32_t> asked) {
  BN_FUZZ_CHECK(fonts.OutlineFaces() == whole.OutlineFaces(), "not the faces of outlines the whole image has");
  for (std::size_t number = 0; number < fonts.OutlineFaces() && number < kFacesTried; ++number) {
    const OutlineFace one = whole.OutlinesAt(number);
    OutlineFace other = fonts.OutlinesAt(number);
    BN_FUZZ_CHECK(other.Valid() && !other.Held() && one.Role() == other.Role() && one.Style() == other.Style() &&
                      one.Units() == other.Units() && one.CapHeight() == other.CapHeight() &&
                      one.Glyphs() == other.Glyphs(),
                  "a face of outlines has other numbers through a map, or is held before it is asked for");
    OutlineGlyph glyph;
    BN_FUZZ_CHECK(!other.Find(asked[0], glyph) && !other.GlyphAt(0, glyph),
                  "a face of outlines that is not held has a glyph");
    const std::size_t before = map.MappedBytes();
    if (!fonts.Hold(other)) {
      BN_FUZZ_CHECK(map.MappedBytes() == before && !other.Held(), "a face that was not held left bytes mapped");
      continue;
    }
    for (const std::uint32_t codePoint : asked) {
      OutlineGlyph same;
      const bool has = one.Find(codePoint, same);
      BN_FUZZ_CHECK(other.Find(codePoint, glyph) == has, "a glyph through a map that the whole image has not");
      BN_FUZZ_CHECK(!has || (glyph.index == same.index && glyph.advance == same.advance &&
                             std::ranges::equal(glyph.outline, same.outline)),
                    "not the glyph, or not the outline, that the whole image gives");
    }
    fonts.ReleaseFaces();
    BN_FUZZ_CHECK(map.MappedBytes() == before && !fonts.OutlinesAt(number).Held(),
                  "a face of outlines given up is still held, or still mapped");
  }
}

// Checks the same image, opened through a map with `room` bytes of room,
// against `whole`, which is the image opened as a span.
void CheckThroughAMap(const Bytes& image, const FontImage& whole, std::span<const std::uint32_t> asked,
                      std::size_t room) {
  bn::test::CopyingByteMap map(image, room);
  {
    FontImage fonts;
    const FontStatus status = fonts.Open(map);
    const std::size_t tables = kHeaderBytes + (whole.Faces() * kFaceBytes) +
                               (whole.OutlineFaces() * kOutlineFaceBytes) +
                               (whole.HasLines() ? whole.Faces() * kLinesBytes : 0);
    const bool checksum = (image[5] & 1U) != 0;
    const auto families =
        (image[5] & 2U) == 0 ? 0 : whole.Faces() + whole.OutlineFaces() + (std::size_t{48} * (image[5] >> 2U));
    const std::size_t head = tables + (checksum ? 4U : 0U) + families;
    BN_FUZZ_CHECK(head <= Get32(image, 8), "the head runs past the image");
    BN_FUZZ_CHECK(whole.LayoutChecksum().has_value() == checksum, "the layout checksum flag disagrees");
    if (checksum) {
      BN_FUZZ_CHECK(whole.LayoutChecksum() == Get32(image, tables), "wrong layout checksum");
    }
    if (status == FontStatus::kNoRoom) {
      BN_FUZZ_CHECK(room < head, "there was room for the tables of faces and their lines, and it was not had");
      BN_FUZZ_CHECK(fonts.Faces() == 0 && map.Stretches() == 0, "an image that was refused has faces, or bytes mapped");
      return;
    }
    BN_FUZZ_CHECK(status == FontStatus::kOk, "an image that opens whole does not open through a map");
    BN_FUZZ_CHECK(fonts.Faces() == whole.Faces(), "not the faces the whole image has");
    BN_FUZZ_CHECK(fonts.LayoutChecksum() == whole.LayoutChecksum(), "a map gives another layout checksum");
    BN_FUZZ_CHECK(map.Stretches() == 1 && map.MappedBytes() == head, "the map does not hold just the head");
    BN_FUZZ_CHECK(fonts.HasLines() == whole.HasLines(),
                  "an image has lines through a map and not whole, or the other way");
    CheckOutlinesThroughAMap(fonts, map, whole, asked);
    for (std::size_t number = 0; number < fonts.Faces() && number < kFacesTried; ++number) {
      const Face one = whole.FaceAt(number);
      Face other = fonts.FaceAt(number);
      BN_FUZZ_CHECK(other.Valid() && one.Role() == other.Role() && one.Style() == other.Style() &&
                        one.Size() == other.Size() && one.Ascent() == other.Ascent() &&
                        one.Descent() == other.Descent() && one.LineHeight() == other.LineHeight() &&
                        one.XHeight() == other.XHeight() && one.Glyphs() == other.Glyphs() &&
                        one.Ligatures() == other.Ligatures() && one.KernFirsts() == other.KernFirsts() &&
                        one.KernSeconds() == other.KernSeconds(),
                    "a face has other numbers through a map");
      const bn::draw::FaceLines wholeLines = whole.Lines(one);
      const bn::draw::FaceLines mappedLines = fonts.Lines(other);
      BN_FUZZ_CHECK(mappedLines.underline == wholeLines.underline &&
                        mappedLines.underlineThickness == wholeLines.underlineThickness &&
                        mappedLines.strikeout == wholeLines.strikeout &&
                        mappedLines.strikeoutThickness == wholeLines.strikeoutThickness,
                    "a face has other lines through a map");
      Glyph glyph;
      Glyph same;
      BN_FUZZ_CHECK(!other.Held() && !other.Missing(glyph) && !other.Find(asked[0], glyph) && other.LastSteps() == 0,
                    "a face that is not held has a glyph");
      // The face's stretch of the image, as this target computes it: from the
      // start of its first table to the end of its last, including its kerning
      // and ligatures if it has any.
      const std::size_t record = kHeaderBytes + (number * kFaceBytes);
      const std::uint64_t rangesAt = Get32(image, record + 16);
      const std::uint64_t glyphsAt = Get32(image, record + 24);
      const std::uint64_t picturesAt = Get32(image, record + 28);
      const std::uint64_t kerningAt = Get32(image, record + 36);
      const std::uint64_t kerningBytes = std::uint64_t{image[record + 40]} * image[record + 41];
      std::uint64_t begins = std::min({rangesAt, glyphsAt, picturesAt});
      std::uint64_t ends = std::max({rangesAt + (std::uint64_t{Get32(image, record + 12)} * kRangeBytes),
                                     glyphsAt + (std::uint64_t{Get32(image, record + 20)} * GlyphBytes(image, record)),
                                     picturesAt + Get32(image, record + 32)});
      if (kerningBytes > 0) {
        begins = std::min(begins, kerningAt);
        ends = std::max(ends, kerningAt + kerningBytes);
      }
      const std::uint64_t ligaturesAt = Get32(image, record + 44);
      const std::uint64_t ligatureBytes = std::uint64_t{image[record + 42]} * kLigatureBytes;
      if (ligatureBytes > 0) {
        begins = std::min(begins, ligaturesAt);
        ends = std::max(ends, ligaturesAt + ligatureBytes);
      }
      const bool held = fonts.Hold(other);
      BN_FUZZ_CHECK(held == (ends - begins <= room - head),
                    "a face is held, or is not, against the room there is for its stretch");
      BN_FUZZ_CHECK(other.Held() == held && fonts.Held() == (held ? 1U : 0U), "a face is not held as Hold() said");
      if (!held) {
        BN_FUZZ_CHECK(map.Stretches() == 1 && !other.Missing(glyph), "a face that was refused left something behind");
        continue;
      }
      BN_FUZZ_CHECK(fonts.HeldBytes() == ends - begins && map.MappedBytes() == head + (ends - begins),
                    "what is mapped for a face is not its own stretch");
      BN_FUZZ_CHECK(fonts.FaceAt(number).Held() && fonts.Hold(other) && fonts.Held() == 1,
                    "a face held is not held when found or asked again");
      // A held face reads only the copy of its stretch. It must return what the
      // same face of the whole image returns.
      std::vector<std::uint32_t> codePoints(asked.begin(), asked.end());
      for (const Range& range : RangesOf(image, record)) {
        codePoints.push_back(range.first);
        codePoints.push_back(range.first + range.count - 1);
      }
      std::vector<Glyph> wholeGlyphs;
      std::vector<Glyph> mappedGlyphs;
      for (const std::uint32_t codePoint : codePoints) {
        const bool found = one.Find(codePoint, glyph);
        BN_FUZZ_CHECK(other.Find(codePoint, same) == found && one.LastSteps() == other.LastSteps(),
                      "a code point is found through a map and not whole, or the other way");
        BN_FUZZ_CHECK(!found || SameGlyph(glyph, same), "a glyph is another through a map");
        if (found && wholeGlyphs.size() < kGlyphsKerned) {
          wholeGlyphs.push_back(glyph);
          mappedGlyphs.push_back(same);
        }
        if (found) {
          const std::span<const std::uint8_t> bytes = fonts.Bytes(same.pictureAt, same.picture.size());
          BN_FUZZ_CHECK(same.picture.empty() ? bytes.empty() : bytes.data() == same.picture.data(),
                        "a picture is not to be had again from where the glyph said it is");
        }
      }
      for (const std::uint32_t index : {std::uint32_t{0}, one.Glyphs() - 1, one.Glyphs(), one.Glyphs() / 2}) {
        const bool found = one.GlyphAt(index, glyph);
        BN_FUZZ_CHECK(other.GlyphAt(index, same) == found && (!found || SameGlyph(glyph, same)),
                      "a glyph by its number is another through a map");
      }
      for (std::size_t first = 0; first < wholeGlyphs.size(); ++first) {
        for (std::size_t second = 0; second < wholeGlyphs.size(); ++second) {
          BN_FUZZ_CHECK(other.Kern(mappedGlyphs[first], mappedGlyphs[second]) ==
                            one.Kern(wholeGlyphs[first], wholeGlyphs[second]),
                        "two glyphs are kerned otherwise through a map");
        }
      }
      for (std::size_t first = 0; first < wholeGlyphs.size(); ++first) {
        for (std::size_t second = 0; second < wholeGlyphs.size(); ++second) {
          for (std::size_t third = 0; third < wholeGlyphs.size(); ++third) {
            const std::array<Glyph, 3> wholeThree = {wholeGlyphs[first], wholeGlyphs[second], wholeGlyphs[third]};
            const std::array<Glyph, 3> mappedThree = {mappedGlyphs[first], mappedGlyphs[second], mappedGlyphs[third]};
            Glyph wholeLigature;
            Glyph mappedLigature;
            const std::size_t made = one.Ligature(wholeThree, wholeLigature);
            BN_FUZZ_CHECK(other.Ligature(mappedThree, mappedLigature) == made &&
                              (made == 0 || SameGlyph(wholeLigature, mappedLigature)),
                          "three glyphs are joined otherwise through a map");
          }
        }
      }
      fonts.ReleaseFaces();
      BN_FUZZ_CHECK(fonts.Held() == 0 && map.Stretches() == 1 && !fonts.FaceAt(number).Held(),
                    "a face given up is still held");
      BN_FUZZ_CHECK(wholeGlyphs.empty() || fonts.FaceAt(number).Kern(wholeGlyphs[0], wholeGlyphs[0]) == 0,
                    "a face given up kerns");
      Glyph joined;
      BN_FUZZ_CHECK(wholeGlyphs.size() < 2 || fonts.FaceAt(number).Ligature(wholeGlyphs, joined) == 0,
                    "a face given up joins");
    }
  }
  BN_FUZZ_CHECK(map.Stretches() == 0 && map.MappedBytes() == 0, "bytes are left mapped when the image is gone");
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  bn::fuzz::Input input(data, size);
  const unsigned choices = input.Byte();
  std::vector<std::uint32_t> asked;
  asked.reserve(4);
  for (int i = 0; i < 4; ++i) {
    asked.push_back(input.Number16());
  }
  const std::span<const std::uint8_t> rest = input.Rest();
  Bytes image(rest.begin(), rest.end());
  if ((choices & 1U) != 0 && image.size() >= kHeaderBytes) {
    for (std::size_t byte = 0; byte < 4; ++byte) {
      image[8 + byte] = static_cast<std::uint8_t>(image.size() >> (8U * byte));
    }
  }

  FontImage fonts;
  const FontStatus status = fonts.Open(image);
  BN_FUZZ_CHECK(status == fonts.Status(), "the status given is not the one kept");
  FontImage again;
  BN_FUZZ_CHECK(again.Open(image) == status && again.Faces() == fonts.Faces(), "the same bytes opened another way");
  if (status != FontStatus::kOk) {
    BN_FUZZ_CHECK(status == FontStatus::kBadImage, "an image was refused for no reason there is");
    BN_FUZZ_CHECK(fonts.Faces() == 0 && !fonts.FaceAt(0).Valid(), "an image that was refused has faces");
    // Opening the image through a map that has room for all of it must fail
    // too.
    bn::test::CopyingByteMap map(image);
    FontImage mapped;
    BN_FUZZ_CHECK(mapped.Open(map) == FontStatus::kBadImage && mapped.Faces() == 0 && map.Stretches() == 0,
                  "an image refused as a span is not refused through a map, or is left mapped");
    return 0;
  }
  BN_FUZZ_CHECK(fonts.Faces() <= FontImage::kMostFaces, "more faces than an image may have");
  BN_FUZZ_CHECK(fonts.Faces() == Get16(image, 6), "not as many faces as the image says");
  BN_FUZZ_CHECK(!fonts.FaceAt(fonts.Faces()).Valid(), "a face past the last");
  for (std::size_t number = 0; number < fonts.Faces() && number < kFacesTried; ++number) {
    CheckFace(image, fonts, number, asked);
  }
  if (fonts.Faces() > kFacesTried) {
    CheckFace(image, fonts, fonts.Faces() - 1, asked);
  }
  BN_FUZZ_CHECK(fonts.OutlineFaces() <= FontImage::kMostOutlineFaces && fonts.OutlineFaces() == Get16(image, 12),
                "not as many faces of outlines as the image says, or more than it may have");
  BN_FUZZ_CHECK(
      fonts.HasLines() == (Get16(image, 14) != 0) && (Get16(image, 14) == 0 || Get16(image, 14) == fonts.Faces()),
      "an image opened whose records of lines are not for none of its faces or all");
  BN_FUZZ_CHECK(!fonts.OutlinesAt(fonts.OutlineFaces()).Valid(), "a face of outlines past the last");
  for (std::size_t number = 0; number < fonts.OutlineFaces() && number < kFacesTried; ++number) {
    CheckOutlines(image, fonts, number, asked);
  }
  // The map has room for the whole image, or only for the part that the input
  // specifies.
  std::size_t room = image.size() * 2;
  if ((choices & 2U) != 0) {
    room = (image.size() * (1 + ((choices >> 2U) & 7U))) / 8;
  }
  CheckThroughAMap(image, fonts, asked, room);
  return 0;
}
