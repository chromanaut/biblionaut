#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

#include "core/byte_map.h"

// The raster image: faces that `bn-font` (tools/font) drew in advance, each at
// one size, and that the code reads in place. docs/fonts.md describes the
// image, and how to build one.
//
// The whole fonts partition can hold one raster image, for the stand-alone text
// and controls viewers. In the partition of the book viewer
// (draw/builtin_face.h), a short raster image with the interface's faces comes
// first. The desktop reads an image from a file.
//
// A face is one role (serif, sans, monospace, fallback, or interface), one
// style, and one size in pixels. It has metrics, a table from code points to
// glyphs, a record and a bitmap for each glyph, kerning, and ligatures. It
// draws glyph 0 for a character that it lacks.
//
// An image can also have faces of outlines: the shapes of some glyphs of a
// role and a style, for letters larger than text, such as a drop cap
// (draw/outline.h, draw/letter.h).
//
// The code does not trust an image. Opening one checks its header, its records,
// and its family names. A lookup in a face examines at most kMostSteps ranges,
// reads only inside the image, and returns either a glyph whose bitmap is
// inside the image or no glyph.

// Every number in the image is little-endian. A header of 16 bytes comes first:
//
//   "BNFN"
//   version         2: Open() rejects any other version
//   flags           bit 0: a layout checksum follows the records of lines
//                   bit 1: a family table follows the checksum. Bits 2 to 7
//                   give the number of names if bit 1 is set.
//   faces     (2)   the number of faces
//   bytes     (4)   the length of the image
//   outlines  (2)   the number of faces of outlines
//   lines     (2)   the number of faces with a record of their lines, which are
//                   the underline and the strike-out: all of them, or 0
//
// After the header come a record for each face, a record for each face of
// outlines, a record of lines for each face, the checksum, and the family
// table, in this order. The records give the offsets of each face's tables and
// bitmaps.

// The record of a face, 48 bytes. The faces are in no particular order.
//
//   role            0 serif, 1 sans, 2 monospace, 3 fallback, 4 interface
//   style           bit 0: bold; bit 1: italic
//   size      (2)   pixels per em
//   ascent    (2)   pixels from the baseline up to the top of the tallest
//                   letters, as the font states it
//   descent   (2)   pixels from the baseline down to the bottom of the
//                   lowest letters, as the font states it
//   line      (2)   pixels from one baseline to the next
//   x-height  (2)   pixels from the baseline to the top of an x
//   ranges    (4)   the number of ranges of code points,
//   at        (4)   and the offset of the first in the image
//   glyphs    (4)   the number of glyphs,
//   at        (4)   and the offset of the first glyph's record
//   bitmaps   (4)   the offset of its bitmaps,
//   bytes     (4)   and their total length
//   kerning   (4)   the offset of its kerning table,
//   firsts          the number of classes of first glyphs, without class 0,
//   seconds         and of second glyphs: both 0 in a face with no kerning
//   ligatures       the number of ligatures
//   moves           1 if its glyph records are 14 bytes, with moves; 0 if they
//                   are 12 bytes
//   at        (4)   the offset of the first ligature

// The tables of a face.
//
// A range, 12 bytes, maps consecutive code points to consecutive glyphs. The
// ranges are in the order of their first code point, and do not overlap.
//
//   first     (4)   the first code point
//   count     (4)   the number of code points
//   glyph     (4)   the glyph of the first code point
//
// The record of a glyph, 12 or 14 bytes:
//
//   advance   (2)   how far it moves the pen, in quarters of a pixel
//   width           the width of its bitmap in pixels,
//   height          and the height
//   left            pixels from the pen to the bitmap's left edge, signed
//   top             pixels from the baseline up to the bitmap's top row, signed
//   first           its class as the first glyph of a kerning pair, or 0
//   second          its class as the second glyph, or 0
//   bitmap    (4)   the offset of its bitmap from the face's first
//   left moved      with moves only: how far `bn-font` moved the glyph's left
//                   side to align its stems with the pixel grid
//                   (fonts/stems.h), in signed 64ths of a pixel
//   right moved     how far it moved the right side, in the same unit
//
// A monospaced face records no moves, so its letters keep their single width.

// A kerning table has a row for each class of first glyphs, and a column for
// each class of second glyphs, both from class 1. Each entry is a signed byte:
// how far to move the second glyph of a pair, in quarters of a pixel. A
// negative number moves it toward the first glyph. Two glyphs are in the same
// class of first glyphs if they kern alike with every glyph that follows them.
// Two glyphs are in the same class of second glyphs if they kern alike with
// every glyph before them. Class 0 is for glyphs that do not kern.
//
// A ligature, 8 bytes, is a glyph that the face draws in place of two or three
// others, such as one glyph for an f and an i:
//
//   first     (2)   the glyphs that it replaces
//   second    (2)
//   third     (2)   0 for a ligature of two glyphs
//   glyph     (2)   the glyph that the face draws in their place, which may
//                   have no character. Such a glyph has a number after those
//                   of the characters' glyphs.
//
// The ligatures are in the order in which the font tries them. The order
// matters if a ligature of three glyphs begins with the two glyphs of another
// ligature.
//
// A bitmap has two bits for each pixel, from the top left, with the first pixel
// in the highest bits of a byte: 0 is paper, and 3 is full ink. Its rows have
// no padding between them, and zero bits fill the last byte.

// The record of a face of outlines, 36 bytes, in no particular order. A unit is
// the font's own design unit.
//
//   role            as for a face
//   style           as for a face
//   units     (2)   the number of units in an em
//   ascent    (2)   units from the baseline up, as for a face
//   descent   (2)   units from the baseline down, as for a face
//   capitals  (2)   units from the baseline to the top of a capital
//   x-height  (2)   units from the baseline to the top of an x
//   ranges    (4)   the number of ranges, which are like a face's,
//   at        (4)   and the offset of the first
//   glyphs    (4)   the number of glyphs, from glyph 0,
//   at        (4)   and the offset of the first glyph's record
//   outlines  (4)   the offset of its outlines,
//   bytes     (4)   and their total length
//
// The record of a glyph with an outline, 8 bytes:
//
//   advance   (2)   how far it moves the pen, in units
//   bytes     (2)   the length of its outline, 0 for a glyph with no ink
//   outline   (4)   the offset of its outline from the face's first

// The record of a face's underline and strike-out, 8 bytes. These records are
// in the order of the faces. `bn-font` reads them from the font's `post` and
// `OS/2` tables.
//
//   underline (2)   pixels from the baseline up to the top of the underline,
//                   signed, so negative below the baseline
//   thickness (2)   its thickness in pixels, 0 if the font has no underline
//   strike    (2)   pixels from the baseline up to the top of the strike-out,
//                   signed
//   thickness (2)   its thickness in pixels, or 0
//
// The layout checksum is a CRC-32 of the image, without the checksum itself and
// without the bitmaps. It covers the outlines, because they determine the size
// of a drop cap.
//
// The family table has one family number for each face, then one for each face
// of outlines, and then the names. A name has a role byte, a length byte, and
// 46 bytes of UTF-8 padded with zeros. The first name of a role is family 0,
// and a role without a name has only family 0.

namespace bn::draw {

inline constexpr std::uint8_t kFontLayoutChecksum = 1U << 0U;

inline constexpr std::uint8_t kFontFamilies = 1U << 1U;
inline constexpr std::size_t kMostFontFamilies = 32;
// The bit of a name's role byte that marks a family whose glyphs come from
// TrueType files, so the image has no face of it.
inline constexpr std::uint8_t kFileFamily = 0x80;
inline constexpr std::size_t kFamilyRecordBytes = 48;
inline constexpr std::size_t kMostFamilyBytes = kFamilyRecordBytes - 2;

// Returns whether `name` is 1 to kMostFamilyBytes bytes of UTF-8 with no
// control characters and no space at either end.
bool ValidFamilyName(std::string_view name) noexcept;

// The result of opening an image.
enum class FontStatus : std::uint8_t {
  kOk = 0,
  kNotOpen,   // Open() has not been called.
  kBadImage,  // The bytes are not valid, or point outside the image.
  kNoRoom,    // The map could not map a part that opening needs.
};

// Returns the name of a status for diagnostics, such as "not open".
const char* FontStatusName(FontStatus status) noexcept;

enum class FaceRole : std::uint8_t {
  kSerif = 0,
  kSans = 1,
  kMono = 2,
  kFallback = 3,
  kUi = 4,  // Only for the text of the screens, never for a book's text.
};

// A face's style, as bits.
inline constexpr std::uint8_t kBold = 1;
inline constexpr std::uint8_t kItalic = 2;

// The code point of a face's small capital of a. Those of b to z follow it, up
// to U+F77A, as in the Adobe Glyph List (`Asmall` to `Zsmall`). A face has them
// if its font does, and if the `bn-font` preset requests them
// (tools/font/small_capitals.h). Text in small capitals uses them in place of
// lowercase letters.
inline constexpr std::uint32_t kFirstSmallCapital = 0xF761;

// The code point of a face's old-style figure 0. Those of 1 to 9 follow it, up
// to U+F739, as in the Adobe Glyph List (`zerooldstyle` to `nineoldstyle`). A
// face has them if its font does, and if the preset requests them.
inline constexpr std::uint32_t kFirstOldstyleFigure = 0xF730;

// The special forms of letters and figures that a run requests. Code() returns
// the code point to look up in a face for a character of the text. The text
// itself does not change.
struct LetterForms {
  bool smallCapitals = false;
  bool oldstyleFigures = false;

  constexpr std::uint32_t Code(std::uint32_t character) const noexcept {
    if (oldstyleFigures && character >= '0' && character <= '9') {
      return kFirstOldstyleFigure + (character - '0');
    }
    if (smallCapitals && character >= 'a' && character <= 'z') {
      return kFirstSmallCapital + (character - 'a');
    }
    return character;
  }
};

// One glyph of a face.
struct Glyph {
  std::uint32_t index = 0;    // Its number in the face.
  std::uint16_t advance = 0;  // Quarters of a pixel.
  std::uint8_t width = 0;     // The size of its bitmap in pixels.
  std::uint8_t height = 0;
  std::int8_t left = 0;                   // Pixels from the pen to the bitmap's left edge,
  std::int8_t top = 0;                    // and from the baseline up to its top row.
  std::span<const std::uint8_t> picture;  // Its bitmap, inside the image; empty for a glyph with no ink.
  std::uint32_t pictureAt = 0;            // The offset of its bitmap in the image.
  // Its kerning classes as the first and the second glyph of a pair, or 0 if it
  // does not kern. They apply only in its own face, number `face` in the image.
  std::uint8_t kernFirst = 0;
  std::uint8_t kernSecond = 0;
  std::uint16_t face = 0;
  // How far fonts::LineUpStems() moved the left and right sides of its bitmap,
  // in 64ths of a pixel. layout::FaceMeasure corrects the pen's steps for them.
  std::int8_t leftMoved = 0;
  std::int8_t rightMoved = 0;

  // Returns the ink of pixel (x, y), from 0 for none to 3 for full. The pixel
  // must be inside the bitmap.
  std::uint8_t Ink(std::uint32_t x, std::uint32_t y) const noexcept {
    const std::uint32_t bit = ((y * width) + x) * 2;
    return static_cast<std::uint8_t>((std::uint32_t{picture[bit / 8]} >> (6U - (bit % 8))) & 3U);
  }
};

// Returns the number of bytes in a glyph's bitmap of `width` by `height`
// pixels.
constexpr std::size_t PictureBytes(std::uint32_t width, std::uint32_t height) noexcept {
  return ((std::size_t{width} * height * 2) + 7) / 8;
}

// The underline and the strike-out of a face, in pixels: the distance from the
// baseline up to the top of each, and its thickness. An underline below the
// baseline has a negative distance. A thickness of 0 means that the font or the
// image does not define the line. FontImage does not validate these numbers.
struct FaceLines {
  std::int16_t underline = 0;
  std::uint16_t underlineThickness = 0;
  std::int16_t strikeout = 0;
  std::uint16_t strikeoutThickness = 0;
};

// The measurements of a font file at one size that layout needs before it
// measures any glyph. A height of zero means that the size is unavailable.
struct LineMetrics {
  std::int16_t ascent = 0;
  std::int16_t descent = 0;
  std::uint16_t height = 0;
  std::uint16_t spaceAdvance = 0;
  FaceLines lines{};
};

// One glyph of a face of outlines.
struct OutlineGlyph {
  std::uint32_t index = 0;    // Its number in the face.
  std::uint16_t advance = 0;  // In the face's units.
  // Its outline, inside the image, in the format of draw/outline.h. It is empty
  // for a glyph with no ink.
  std::span<const std::uint8_t> outline;
};

// The outlines that an image has for one role and style. Use it only while the
// image is open, and use its glyphs only until the image releases its faces.
class OutlineFace {
 public:
  // The most ranges that Find() examines.
  static constexpr std::uint32_t kMostSteps = 33;

  OutlineFace() noexcept = default;

  bool Valid() const noexcept { return !record_.empty(); }
  // Returns whether its tables and outlines are readable, as Face::Held() does.
  bool Held() const noexcept { return held_; }

  FaceRole Role() const noexcept;
  std::uint8_t Style() const noexcept;
  // Returns the number of units in an em, which is not 0 in a valid face.
  std::uint16_t Units() const noexcept;
  std::int16_t Ascent() const noexcept;
  std::int16_t Descent() const noexcept;
  std::uint16_t CapHeight() const noexcept;
  std::uint16_t XHeight() const noexcept;
  std::uint32_t Glyphs() const noexcept;

  // Writes the glyph for `codePoint` into `glyph`. Returns false if the face
  // has no outline for it, if the face is not held, or if the glyph's record is
  // invalid.
  bool Find(std::uint32_t codePoint, OutlineGlyph& glyph) const noexcept;
  // Writes glyph `index` into `glyph`, and fails as Find() does.
  bool GlyphAt(std::uint32_t index, OutlineGlyph& glyph) const noexcept;

  // Returns the number of ranges that the last Find() examined.
  std::uint32_t LastSteps() const noexcept { return steps_; }

 private:
  friend class FontImage;
  OutlineFace(std::span<const std::uint8_t> record, std::size_t index) noexcept : record_(record), index_(index) {}

  std::span<const std::uint8_t> From(std::size_t at) const noexcept { return bytes_.subspan(at - base_); }

  std::span<const std::uint8_t> record_;  // The face's 36 bytes.
  std::size_t index_ = 0;                 // Its number among the faces of outlines.
  std::span<const std::uint8_t> bytes_;
  std::size_t base_ = 0;
  bool held_ = false;
  mutable std::uint32_t steps_ = 0;
};

// One face of an image. Use it only while the image is open, and use its glyphs
// only until the image releases its faces.
class Face {
 public:
  // The most ranges that Find() examines.
  static constexpr std::uint32_t kMostSteps = 33;

  Face() noexcept = default;

  // Returns whether this is a face. An invalid face has no glyphs.
  bool Valid() const noexcept { return !record_.empty(); }
  // Returns whether its tables and bitmaps are readable. They always are in an
  // image opened as a span. In an image opened through a core::ByteMap, the
  // caller must first call FontImage::Hold(). A face that is not held has
  // metrics, but no glyphs.
  bool Held() const noexcept { return held_; }

  FaceRole Role() const noexcept;
  std::uint8_t Style() const noexcept;
  std::uint16_t Size() const noexcept;
  std::int16_t Ascent() const noexcept;
  std::int16_t Descent() const noexcept;
  std::uint16_t LineHeight() const noexcept;
  std::uint16_t XHeight() const noexcept;
  std::uint32_t Glyphs() const noexcept;

  // Writes the glyph for `codePoint` into `glyph`. Returns false if the face
  // has no such glyph, if the face is not held, or if the glyph's record is
  // invalid.
  bool Find(std::uint32_t codePoint, Glyph& glyph) const noexcept;
  // Writes glyph `index` into `glyph`, and fails as Find() does.
  bool GlyphAt(std::uint32_t index, Glyph& glyph) const noexcept;
  // Writes the glyph for a character that the face lacks, which is glyph 0.
  bool Missing(Glyph& glyph) const noexcept { return GlyphAt(0, glyph); }

  // Returns the kerning of `second` after `first`, in quarters of a pixel,
  // negative if they move closer together. Returns 0 if the face does not kern
  // them, or if either glyph is from another face.
  std::int8_t Kern(const Glyph& first, const Glyph& second) const noexcept;
  // The numbers of its kerning classes, and the size of its kerning table. All
  // are 0 for a face that does not kern.
  std::uint8_t KernFirsts() const noexcept;
  std::uint8_t KernSeconds() const noexcept;
  std::size_t KerningBytes() const noexcept { return std::size_t{KernFirsts()} * KernSeconds(); }

  // Finds the first ligature in the face's list for the first two or three of
  // `glyphs`, which are consecutive in a line. Writes its glyph into
  // `ligature`, and returns the number of glyphs that it replaces. Returns 0,
  // and does not change `ligature`, if no ligature matches, or if the glyphs
  // are from another face. The search examines at most 255 ligatures.
  std::size_t Ligature(std::span<const Glyph> glyphs, Glyph& ligature) const noexcept;
  // Returns the number of ligatures.
  std::uint8_t Ligatures() const noexcept;
  // Returns a mask with which a caller can skip glyphs that begin no ligature.
  // If bit (index % 64) is clear, glyph `index` begins no ligature. If the bit
  // is set, the glyph may begin a ligature. Returns 0 for a face that is not
  // held.
  std::uint64_t LigatureFirsts() const noexcept;

  // Returns the number of ranges that the last Find() examined.
  std::uint32_t LastSteps() const noexcept { return steps_; }

 private:
  friend class FontImage;
  Face(std::span<const std::uint8_t> record, std::size_t index) noexcept : record_(record), index_(index) {}

  // Returns whether this face returned `glyph`. Two images can each have a face
  // with the same number, so this also compares the addresses of the bitmaps.
  bool Owns(const Glyph& glyph) const noexcept {
    return glyph.face == index_ && glyph.pictureAt >= base_ && glyph.pictureAt - base_ <= bytes_.size() &&
           From(glyph.pictureAt).data() == glyph.picture.data();
  }

  // Returns the readable bytes from offset `at` in the image. The caller must
  // check that `at` is in them.
  std::span<const std::uint8_t> From(std::size_t at) const noexcept { return bytes_.subspan(at - base_); }

  std::span<const std::uint8_t> record_;  // The face's 48 bytes.
  std::size_t index_ = 0;                 // Its number in the image.
  // The bytes that this face can read, and their offset in the image: either
  // the whole image, or the stretch that FontImage::Hold() mapped.
  std::span<const std::uint8_t> bytes_;
  std::size_t base_ = 0;
  bool held_ = false;
  mutable std::uint32_t steps_ = 0;
};

// Opens a raster image, and finds its faces.
//
// Open it from a span if all of its bytes are readable. Open it through a
// core::ByteMap on a device that cannot map the whole image. Only the header
// and the records then stay mapped, so a face has metrics but no glyphs until
// the caller holds it. Hold() maps the one stretch of the image that contains
// the face's tables and bitmaps, which `bn-font` writes together. A caller
// holds the faces of a page, and releases them before it holds those of the
// next page.
class FontImage {
 public:
  // The most faces in an image. Open() rejects an image with more.
  static constexpr std::size_t kMostFaces = 1024;
  // The most faces of outlines in an image. Open() rejects an image with more.
  static constexpr std::size_t kMostOutlineFaces = 64;
  // The most faces of both kinds together that the caller can hold at once.
  static constexpr std::size_t kMostHeld = 16;

  FontImage() noexcept = default;
  ~FontImage() { Close(); }
  FontImage(const FontImage&) = delete;
  FontImage& operator=(const FontImage&) = delete;

  // Opens the image at the start of `image`, which must stay readable and
  // unchanged until Close(). Every face is held.
  [[nodiscard]] FontStatus Open(std::span<const std::uint8_t> image) noexcept;
  // Opens the image at the start of `map`, which must outlive this object or
  // stay valid until Close(). The header, the records, the checksum, and the
  // family table stay mapped, and occupy at most 62,292 bytes.
  [[nodiscard]] FontStatus Open(core::ByteMap& map) noexcept;
  // Unmaps everything, and closes the image.
  void Close() noexcept;
  FontStatus Status() const noexcept { return status_; }

  // Returns the checksum that `bn-font` wrote in the image, or nothing if the
  // image has none or is not open. This does not check the image against it.
  std::optional<std::uint32_t> LayoutChecksum() const noexcept;

  // Maps the tables and the bitmaps of `face`, so that it has glyphs. Returns
  // false, and changes nothing, if `face` is not from this image, if kMostHeld
  // other faces are held, or if the map fails. If the caller finds a held face
  // again, the new Face is held too.
  [[nodiscard]] bool Hold(Face& face) noexcept;
  // Does the same for a face of outlines.
  [[nodiscard]] bool Hold(OutlineFace& face) noexcept;
  // Unmaps every held face. Do not use those faces or their glyphs afterward:
  // find the faces again. This does nothing in an image opened as a span.
  void ReleaseFaces() noexcept;
  // The number of held faces, and the bytes of the image that they map. Both
  // are 0 in an image opened as a span.
  std::size_t Held() const noexcept { return held_; }
  std::size_t HeldBytes() const noexcept;
  // Returns `length` bytes of the image from offset `at`, or an empty span if
  // they are not readable. In an image opened through a map, only the bytes of
  // held faces are readable. A caller uses this to read a bitmap again from
  // Glyph::pictureAt.
  std::span<const std::uint8_t> Bytes(std::size_t at, std::size_t length) const noexcept;

  std::size_t Faces() const noexcept { return faces_; }
  // Returns face `index` in the image's order, or an invalid face.
  Face FaceAt(std::size_t index) const noexcept;
  // Returns the face whose bitmaps contain the `length` bytes at offset `at`.
  // Returns an invalid face if `length` is 0, or if no face or more than one
  // contains them. This reads only the records.
  Face FaceForPicture(std::size_t at, std::size_t length) const noexcept;
  // Returns the face of `role` and `style` at `size` pixels, or an invalid
  // face.
  Face Find(FaceRole role, std::uint8_t style, std::uint16_t size) const noexcept;
  // Returns the face of `role` at `size` in the nearest style: first `style`
  // itself, then bold and then italic for bold italic, and then regular.
  // Returns an invalid face if the image has none of them.
  Face Nearest(FaceRole role, std::uint8_t style, std::uint16_t size) const noexcept;

  // Returns whether the image has records of its faces' lines.
  bool HasLines() const noexcept { return lines_; }
  // Returns the lines of `face`, which need not be held. Returns lines with
  // thickness 0 if the image has no record of them, or if `face` is not from
  // this image.
  FaceLines Lines(const Face& face) const noexcept;

  // The number of faces of outlines. OutlinesAt(), FindOutlines(), and
  // NearestOutlines() work like FaceAt(), Find(), and Nearest().
  std::size_t OutlineFaces() const noexcept { return outlineFaces_; }
  OutlineFace OutlinesAt(std::size_t index) const noexcept;
  OutlineFace FindOutlines(FaceRole role, std::uint8_t style) const noexcept;
  OutlineFace NearestOutlines(FaceRole role, std::uint8_t style) const noexcept;

 private:
  // A held face: its number, its stretch of the image, and the stretch's
  // offset. The numbers of faces of outlines follow those of the other faces.
  struct HeldFace {
    std::size_t index = 0;
    std::span<const std::uint8_t> bytes;
    std::size_t base = 0;
  };

  // Maps the image from `begins` to `ends` for face `index`, or finds the
  // mapping that the face already has. Writes the stretch and its offset into
  // `bytes` and `base`.
  bool HoldStretch(std::size_t index, std::uint64_t begins, std::uint64_t ends, std::span<const std::uint8_t>& bytes,
                   std::size_t& base) noexcept;
  std::span<const std::uint8_t> OutlineRecord(std::size_t index) const noexcept;
  // Returns whether `face` is from this image.
  bool Owns(const Face& face) const noexcept;

  friend class FontCatalog;
  // The family table in head_, empty for an image without names.
  std::span<const std::uint8_t> familyTable_;
  // The header and the records, or the whole image if it was opened as a span.
  std::span<const std::uint8_t> head_;
  core::ByteMap* map_ = nullptr;  // Null in an image opened as a span.
  std::array<HeldFace, kMostHeld> heldFaces_{};
  std::size_t held_ = 0;
  std::size_t faces_ = 0;
  std::size_t outlineFaces_ = 0;
  FontStatus status_ = FontStatus::kNotOpen;
  bool lines_ = false;
};

// A typeface of one role in a catalog. The serif and the sans role can each
// have several families, numbered from 0. Any other role has only family 0 in
// an image. The book viewer also uses fallback families, as numbers for its
// symbol files (draw/builtin_face.h).
struct FamilyId {
  FaceRole kind = FaceRole::kSerif;
  std::uint8_t number = 0;
  bool operator==(const FamilyId&) const noexcept = default;
};

struct FaceId {
  FamilyId family;
  std::uint8_t style = 0;
  bool operator==(const FaceId&) const noexcept = default;
};

// Finds faces by family in one open image, which must outlive the catalog.
//
// The family numbers come from the image's family table. In an image without
// one, every face has number 0. A caller can supply its own numbers in
// `families`: one for each face, then one for each face of outlines. They must
// stay unchanged while the catalog is in use. If `families` has the wrong
// length, the catalog finds no face.
class FontCatalog {
 public:
  explicit FontCatalog(const FontImage& image, std::span<const std::uint8_t> families = {}) noexcept
      : image_(image), families_(families) {}

  // Returns the number of families that the reader can choose in the serif or
  // the sans role, and 0 for another role.
  std::uint8_t Count(FaceRole kind) const noexcept;
  // Returns an empty name for a family without one.
  std::string_view Name(FamilyId family) const noexcept;
  // Returns the family with this name, or family 0 if the image has none.
  FamilyId Preferred(FaceRole kind, std::string_view name) const noexcept;

  Face Find(FaceId id, std::uint16_t size) const noexcept;
  Face Nearest(FaceId id, std::uint16_t size) const noexcept;
  OutlineFace FindOutlines(FaceId id) const noexcept;
  OutlineFace NearestOutlines(FaceId id) const noexcept;

  // Returns the size nearest to `size` at which Nearest() finds a face, the
  // smaller of two equally near sizes, or 0 if the family has none.
  std::uint16_t NearestSize(FaceId id, std::uint16_t size) const noexcept;
  // Returns the image's checksum, or nothing if the caller supplied the family
  // numbers, which the checksum does not cover.
  std::optional<std::uint32_t> LayoutChecksum() const noexcept {
    return families_.empty() ? image_.LayoutChecksum() : std::nullopt;
  }

  // Fills `sizes` with the sizes of the family's regular faces, in ascending
  // order, and returns their number. Skips the largest if `sizes` is too short.
  std::size_t Sizes(FamilyId family, std::span<std::uint16_t> sizes) const noexcept;

 private:
  bool Matches(std::size_t index, FamilyId family, FaceRole kind) const noexcept;
  const FontImage& image_;
  std::span<const std::uint8_t> families_;
};

}  // namespace bn::draw
