#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

#include "core/byte_map.h"

// The fonts image: every face that the firmware draws text in, at every size
// that it draws it, in one contiguous block of bytes that the firmware reads in
// place. On the device, the image is the flash partition called `fonts`, mapped
// into the processor's address space; on the desktop, it is a file that the
// application reads into memory. `bn-font` (tools/font) makes it from font
// files.
//
// A face is one role (serif, sans, monospace, fallback or interface),
// one style (regular, italic, bold, bold italic) and one
// size in pixels. Each face has its metrics, a table that maps code points to
// glyphs, a record for each glyph, and the glyphs' pictures. A face's glyph 0
// is the glyph drawn for a character that the face has no glyph for.
//
// A face may have kerning: it places two consecutive glyphs closer together, or
// further apart, than their advances alone would. For kerning, `bn-font` sorts
// the face's glyphs into classes twice. Glyphs that kern alike with whatever
// follows them share a class as the first glyph of a pair, and glyphs that kern
// alike after whatever precedes them share a class as the second. The face has
// a table with a number for each combination of a first class and a second
// class. A glyph that never kerns as the first glyph of a pair has first class
// 0, and likewise as the second, and the table has no entries for class 0.
//
// A face may have ligatures: a glyph that the face draws in place of two or
// three consecutive glyphs, such as one glyph for an f followed by an i. The
// face has a list of its ligatures, each of which names the glyphs that make it
// up and the glyph that replaces them. The replacing glyph is a glyph of the
// face like any other. It may be a character's own glyph, or a glyph that no
// character maps to, whose number comes after the numbers of the characters'
// glyphs. It kerns by its own classes. The font determines which glyphs a face
// joins, and this code knows nothing about particular letters.
//
// The image is not trusted. Opening it examines its header and its table of
// faces, and nothing else. Whatever a face's tables hold, finding a glyph
// examines at most kMostSteps of the face's ranges, reads nothing outside the
// image, and returns either a picture that lies wholly inside the image or no
// glyph.
//
// An image may also have outlines: for a role and a style, the shapes of some
// of its font's glyphs as the font draws them, independent of size. They are
// for letters far larger than text, such as a drop cap beside several lines of
// a paragraph. The code fills an outline when it needs the letter
// (draw/letter.h), so the image does not need a picture of the letter at every
// size it might be drawn at. Such a face of outlines has its font's metrics in
// the font's own units, a table that maps code points to glyphs as a face has,
// and, for each glyph, its advance and its outline (draw/outline.h describes
// the outline format). `bn-font` determines which glyphs have outlines. An
// image made before outlines existed has none, and code that does not know
// about outlines reads an image that has them as it would read one without
// them.
//
// An image may record where each face's font draws an underline and a line
// through its text, a strike-out, in pixels at the face's size: the top of each
// line, from the OpenType font's `post` and `OS/2` tables, and the line's
// thickness, both of which `bn-font` rounds to whole pixels. An image made
// before lines existed has none, and code that does not know about lines reads
// an image that has them as it would read one without them.
//
// The code can open an image in one of two ways: as a span of bytes, where all
// of the image can be read at once, or through a core::ByteMap, for a device
// that does not have the address space to map a whole image. When the image is
// opened through a map, only its header, its tables of faces of both kinds,
// its line records, checksum and family table stay readable. A face reports its role,
// style, size, metrics and lines from these at any time, and has glyphs once it
// is held (FontImage::Hold()). Holding a face makes readable the one stretch of
// the image that holds its tables, including its kerning and ligatures, and its
// pictures. `bn-font` writes a face's tables and pictures together; an image
// that scatters them requires a larger stretch than may be available. So the
// caller holds the faces that a page is laid out in, and releases them before
// it holds the next page's faces.
//
// The layout, whose numbers are little-endian:
//
//   header, 16 bytes:
//     "BNFN"
//     version         2: Open() rejects an image of any other version
//     flags           bit 0: a layout checksum follows the records of lines
//                     bit 1: a family table follows the checksum. Bits 2 to 7
//                     give the number of names when bit 1 is set.
//     faces     (2)   how many faces there are
//     bytes     (4)   how long the image is
//     outlines  (2)   how many faces of outlines there are
//     lines     (2)   how many faces have a record of their lines: all of
//                     them, or none
//   a record for each face, 48 bytes, in no particular order:
//     role            0 serif, 1 sans, 2 monospace, 3 fallback, 4 interface
//     style           bit 0: bold; bit 1: italic
//     size      (2)   the size it was rasterized at, in pixels per em
//     ascent    (2)   pixels from the baseline up to the top of the tallest
//                     letters, as the font states it
//     descent   (2)   pixels from the baseline down to the bottom of the
//                     lowest letters, as the font states it
//     line      (2)   pixels from one baseline to the next
//     x-height  (2)   pixels from the baseline to the top of an x
//     ranges    (4)   how many ranges of code points the face has,
//     at        (4)   and where the first is, from the image's start
//     glyphs    (4)   how many glyphs it has,
//     at        (4)   and where the first glyph's record is
//     pictures  (4)   where its pictures begin,
//     bytes     (4)   and how many bytes they occupy
//     kerning   (4)   where its kerning table begins,
//     firsts          how many classes its glyphs fall into as the first
//                     glyph of a kerning pair, not counting the class of
//                     glyphs that do not kern,
//     seconds         and how many as the second glyph: 0 for both in a
//                     face with no kerning
//     ligatures       how many ligatures it has,
//     moves           1 if its glyphs' records store how far `bn-font`
//                     moved their sides, and are 14 bytes each; 0 if they
//                     do not, and are 12 bytes each, as in a face where
//                     `bn-font` aligned no glyph's stems and moved no
//                     glyph's sides
//     at        (4)   and where the first ligature is
//   a range, 12 bytes: consecutive code points that map to consecutive glyphs
//     first     (4)   the first code point
//     count     (4)   how many
//     glyph     (4)   the glyph of the first code point
//   ranges are in order of their first code point, and do not overlap.
//   a glyph's record, 12 bytes, or 14 in a face that stores its moves:
//     advance   (2)   how far it moves the pen, in quarters of a pixel
//     width           its picture's width in pixels,
//     height          and height
//     left            pixels from the pen to the picture's left edge
//     top             pixels from the baseline up to the picture's top row
//     first           its class as the first glyph of a kerning pair: 0 if
//                     it never kerns as the first, and 1 or more otherwise
//     second          its class as the second glyph, likewise
//     picture   (4)   where its picture begins, from the start of the
//                     face's pictures
//   and in a face that stores its moves:
//     left moved      how far `bn-font` moved the glyph's left side
//                     horizontally to align its stems with the pixel grid,
//                     in signed 64ths of a pixel (tools/font/stems.h): 0 for
//                     a glyph whose stems it did not align
//     right moved     and its right side, likewise
//   A face of a monospaced font stores no moves, so its letters keep their
//   single width (layout/face_measure.h).
//   a kerning table: for each first class from 1 up, in order, a signed byte
//   for each second class from 1 up: how much further along the second
//   glyph goes, in quarters of a pixel. A negative value brings the two
//   closer together.
//   a ligature, 8 bytes:
//     first     (2)   the glyphs it replaces, in order:
//     second    (2)   the first two,
//     third     (2)   and the third, or 0 for a ligature of two glyphs
//     glyph     (2)   the glyph drawn in their place
//   where a ligature of three glyphs begins with the same two glyphs as a
//   ligature of two, Face::Ligature() uses whichever comes first in the
//   list: `bn-font` keeps the order in which the font tries its ligatures.
//   a picture: its rows from the top, two bits per pixel, the first pixel in
//   the highest two bits of the first byte, with no padding between rows and
//   zero bits filling out the last byte: 0 is paper, 3 full ink.
//   after the faces' records, a record for each face of outlines, 36 bytes,
//   in no particular order:
//     role            as a face's
//     style           as a face's
//     units     (2)   how many of the font's units make an em: every measure
//                     of the face is in these units
//     ascent    (2)   units from the baseline up to the top of the tallest
//                     letters, as the font states it
//     descent   (2)   units from the baseline down to the bottom of the
//                     lowest letters, as the font states it
//     capitals  (2)   units from the baseline to the top of a capital
//     x-height  (2)   units from the baseline to the top of an x
//     ranges    (4)   how many ranges of code points it has,
//     at        (4)   and where the first is: ranges as a face's, the glyphs
//                     numbered from 0
//     glyphs    (4)   how many glyphs it has,
//     at        (4)   and where the first glyph's record is
//     outlines  (4)   where its outlines begin,
//     bytes     (4)   and how many bytes they occupy
//   a record of a glyph that has an outline, 8 bytes:
//     advance   (2)   how far it moves the pen, in units
//     bytes     (2)   how long its outline is: 0 for a glyph with nothing to
//                     draw
//     outline   (4)   where its outline begins, from the start of the face's
//                     outlines
//   after the records of faces of outlines, a record of the lines of each
//   face, in the order of the faces, 8 bytes:
//     underline (2)   pixels from the baseline up to the top of the
//                     underline, signed: a negative value is below the
//                     baseline
//     thickness (2)   its thickness in pixels: 0 for a face whose font does
//                     not define an underline
//     strike    (2)   pixels from the baseline up to the top of the
//                     strike-out, signed
//     thickness (2)   likewise
//   if bit 0 of the flags is set, after the last record of lines:
//     checksum  (4)   CRC-32 of the image in file order, skipping these four
//                     bytes and the bitmap pictures of each face. Outlines
//                     count because they determine the size of a drop cap.
//   If bit 1 is set, one family number per bitmap face, then per outline,
//   followed by the names. Each name record has a role byte, a length byte
//   and 46 bytes of UTF-8 padded with zeros. Numbers start at zero per role
//   in name record order. Unnamed roles use number zero throughout.

namespace bn::draw {

inline constexpr std::uint8_t kFontLayoutChecksum = 1U << 0U;

inline constexpr std::uint8_t kFontFamilies = 1U << 1U;
inline constexpr std::size_t kMostFontFamilies = 32;
// A named family supplied by a runtime file has no bitmap or outline
// record in the UI image. Bit 7 in its family record identifies it.
inline constexpr std::uint8_t kFileFamily = 0x80;
inline constexpr std::size_t kFamilyRecordBytes = 48;
inline constexpr std::size_t kMostFamilyBytes = kFamilyRecordBytes - 2;

bool ValidFamilyName(std::string_view name) noexcept;

// The result of opening an image.
enum class FontStatus : std::uint8_t {
  kOk = 0,
  kNotOpen,   // Open() has not been called.
  kBadImage,  // The bytes are not a fonts image, or point outside it.
  kNoRoom,    // The map could not make its header and table of faces readable.
};

// The name of a status, for diagnostics: "ok", "not open", ...
const char* FontStatusName(FontStatus status) noexcept;

enum class FaceRole : std::uint8_t {
  kSerif = 0,
  kSans = 1,
  kMono = 2,
  kFallback = 3,
  kUi = 4,  // Only for screen text. Never a reading family.
};

// A face's style, as bits.
inline constexpr std::uint8_t kBold = 1;
inline constexpr std::uint8_t kItalic = 2;

// The character at which a face may have its small capital of a, followed by
// those of b to z in order, up to U+F77A: where the Adobe Glyph List puts small
// capitals A to Z (`Asmall` to `Zsmall`). `bn-font` draws a face's own small
// capitals there when a preset requests them (tools/font/small_capitals.h), and
// the measure draws them in place of lowercase letters in text styled in small
// capitals (layout/face_measure.h).
inline constexpr std::uint32_t kFirstSmallCapital = 0xF761;

// The character at which a face may have its old-style figure 0, followed by
// those of 1 to 9 in order, up to U+F739: where the Adobe Glyph List puts them
// (`zerooldstyle` to `nineoldstyle`). `bn-font` draws a face's own old-style
// figures there when a preset requests them (tools/font/small_capitals.h), and
// the measure draws them in place of figures in text styled with old-style
// figures (layout/face_measure.h).
inline constexpr std::uint32_t kFirstOldstyleFigure = 0xF730;

// Use the same internal code points for a run's requested forms when
// selecting file glyphs and looking them up in a measured or installed
// face. The text and the byte offsets of line breaks stay unchanged.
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
  std::uint32_t index = 0;    // Which of the face's glyphs.
  std::uint16_t advance = 0;  // Quarters of a pixel.
  std::uint8_t width = 0;     // Its picture's size in pixels.
  std::uint8_t height = 0;
  std::int8_t left = 0;                   // Pixels from the pen to the picture's left edge,
  std::int8_t top = 0;                    // and from the baseline up to its top row.
  std::span<const std::uint8_t> picture;  // Inside the image; empty for a glyph with nothing to draw.
  std::uint32_t pictureAt = 0;            // Where in the image the picture begins, from the image's start.
  // Its kerning classes, as the first glyph of a pair and as the second: 0 for
  // a glyph that does not kern. They have meaning only in its own face, which
  // is face number `face` of the image.
  std::uint8_t kernFirst = 0;
  std::uint8_t kernSecond = 0;
  std::uint16_t face = 0;
  // How far `bn-font` moved its picture's left and right sides horizontally
  // from where its outline puts them, to align its stems with the pixel grid,
  // in 64ths of a pixel. The measure includes these in the pen's step from this
  // glyph to the next (layout/face_measure.h).
  std::int8_t leftMoved = 0;
  std::int8_t rightMoved = 0;

  // How much ink pixel (x, y) of the picture has: 0 for none, 3 for full. The
  // pixel must be inside the picture.
  std::uint8_t Ink(std::uint32_t x, std::uint32_t y) const noexcept {
    const std::uint32_t bit = ((y * width) + x) * 2;
    return static_cast<std::uint8_t>((std::uint32_t{picture[bit / 8]} >> (6U - (bit % 8))) & 3U);
  }
};

// The number of bytes that a picture `width` by `height` occupies.
constexpr std::size_t PictureBytes(std::uint32_t width, std::uint32_t height) noexcept {
  return ((std::size_t{width} * height * 2) + 7) / 8;
}

// Where a face's font draws an underline and a strike-out, in pixels at the
// face's size: the top of each line, measured up from the baseline (an
// underline's top is below the baseline, so it is negative), and its thickness.
// A line with thickness 0 is one that the image does not record: an image made
// before lines existed records none, and a font may not define a line. The
// image is not trusted: the numbers are whatever its bytes hold.
struct FaceLines {
  std::int16_t underline = 0;
  std::uint16_t underlineThickness = 0;
  std::int16_t strikeout = 0;
  std::uint16_t strikeoutThickness = 0;
};

// The metrics available before a page selects its individual glyphs.
// A zero height means this size is unavailable.
struct LineMetrics {
  std::int16_t ascent = 0;
  std::int16_t descent = 0;
  std::uint16_t height = 0;
  std::uint16_t spaceAdvance = 0;
  FaceLines lines{};
};

// One glyph of a face of outlines.
struct OutlineGlyph {
  std::uint32_t index = 0;    // Which of the face's glyphs.
  std::uint16_t advance = 0;  // In the face's units.
  // Its outline, inside the image, in the format that draw/outline.h reads;
  // empty for a glyph with nothing to draw.
  std::span<const std::uint8_t> outline;
};

// The outlines that an image has for one role and style. The same limits apply
// as to a Face: use it only while the image's bytes stay where they were, and
// use its glyphs only until the image's faces are released.
class OutlineFace {
 public:
  // The most steps that finding a glyph takes: examining a range is a step.
  static constexpr std::uint32_t kMostSteps = 33;

  OutlineFace() noexcept = default;

  bool Valid() const noexcept { return !record_.empty(); }
  // Whether its tables and outlines can be read, as for a Face.
  bool Held() const noexcept { return held_; }

  FaceRole Role() const noexcept;
  std::uint8_t Style() const noexcept;
  // How many units make an em: never 0 in a valid face.
  std::uint16_t Units() const noexcept;
  std::int16_t Ascent() const noexcept;
  std::int16_t Descent() const noexcept;
  std::uint16_t CapHeight() const noexcept;
  std::uint16_t XHeight() const noexcept;
  std::uint32_t Glyphs() const noexcept;

  // Writes the glyph for `codePoint` into `glyph`. False if the face has no
  // outline for it, or if the glyph's entries in the face's tables point
  // outside what can be read of the image.
  bool Find(std::uint32_t codePoint, OutlineGlyph& glyph) const noexcept;
  // Glyph `index`. Fails as Find() does.
  bool GlyphAt(std::uint32_t index, OutlineGlyph& glyph) const noexcept;

  // How many steps the last Find() took.
  std::uint32_t LastSteps() const noexcept { return steps_; }

 private:
  friend class FontImage;
  OutlineFace(std::span<const std::uint8_t> record, std::size_t index) noexcept : record_(record), index_(index) {}

  std::span<const std::uint8_t> From(std::size_t at) const noexcept { return bytes_.subspan(at - base_); }

  std::span<const std::uint8_t> record_;  // The face's 36 bytes.
  std::size_t index_ = 0;                 // Which of the image's faces of outlines.
  std::span<const std::uint8_t> bytes_;
  std::size_t base_ = 0;
  bool held_ = false;
  mutable std::uint32_t steps_ = 0;
};

// One face of an image. Use it only while the image's bytes stay where they
// were when the face was found, and use its glyphs only until the image's faces
// are released.
class Face {
 public:
  // The most steps that finding a glyph takes: examining a range is a step.
  static constexpr std::uint32_t kMostSteps = 33;

  Face() noexcept = default;

  // Whether this is a face. An invalid face has no glyphs.
  bool Valid() const noexcept { return !record_.empty(); }
  // Whether its tables and pictures can be read. A face of an image opened as a
  // span always can; a face of an image opened through a core::ByteMap can once
  // FontImage::Hold() has held it. A face that is not held has its metrics and
  // no glyphs.
  bool Held() const noexcept { return held_; }

  FaceRole Role() const noexcept;
  std::uint8_t Style() const noexcept;
  std::uint16_t Size() const noexcept;
  std::int16_t Ascent() const noexcept;
  std::int16_t Descent() const noexcept;
  std::uint16_t LineHeight() const noexcept;
  std::uint16_t XHeight() const noexcept;
  std::uint32_t Glyphs() const noexcept;

  // Writes the glyph for `codePoint` into `glyph`. False if the face has none,
  // or if the glyph's entries in the face's tables point outside what can be
  // read of the image.
  bool Find(std::uint32_t codePoint, Glyph& glyph) const noexcept;
  // Glyph `index`. Fails as Find() does.
  bool GlyphAt(std::uint32_t index, Glyph& glyph) const noexcept;
  // The glyph drawn for a character that the face has no glyph for: glyph 0.
  bool Missing(Glyph& glyph) const noexcept { return GlyphAt(0, glyph); }

  // How much further along `second` goes when it follows `first` than the
  // advance of `first` places it: in quarters of a pixel, and negative when the
  // two move closer together. 0 unless this face returned both glyphs and kerns
  // them. It reads one byte of the image.
  std::int8_t Kern(const Glyph& first, const Glyph& second) const noexcept;
  // How many kerning classes its glyphs fall into, as the first glyph of a pair
  // and as the second, and how many bytes its table occupies: 0 of each for a
  // face that does not kern.
  std::uint8_t KernFirsts() const noexcept;
  std::uint8_t KernSeconds() const noexcept;
  std::size_t KerningBytes() const noexcept { return std::size_t{KernFirsts()} * KernSeconds(); }

  // If the face has a ligature of the first two or three of `glyphs`, which are
  // consecutive in a line, writes the glyph that the face draws in their place
  // into `ligature`, and returns how many glyphs it replaces. Returns 0, and
  // leaves `ligature` unchanged, if the face has no ligature of them, if there
  // are fewer than two, if this face did not return both of the first two, or
  // if the glyph that its list names cannot be read. It uses the first ligature
  // in the list that matches. It examines each ligature at most once: at most
  // 255, whatever the image holds.
  std::size_t Ligature(std::span<const Glyph> glyphs, Glyph& ligature) const noexcept;
  // How many ligatures it has.
  std::uint8_t Ligatures() const noexcept;
  // A mask of the glyphs that begin a ligature, for a caller that iterates over
  // many glyphs and does not want to search the list for each: bit n is set if
  // a glyph whose number is n more than a multiple of 64 begins one. So a glyph
  // whose bit is clear begins no ligature, and a glyph whose bit is set may
  // begin one. It reads the list once. It returns 0 for a face that is
  // not held.
  std::uint64_t LigatureFirsts() const noexcept;

  // How many steps the last Find() took.
  std::uint32_t LastSteps() const noexcept { return steps_; }

 private:
  friend class FontImage;
  Face(std::span<const std::uint8_t> record, std::size_t index) noexcept : record_(record), index_(index) {}

  // Independent runtime images each start at face zero. Check the
  // backing span as well as the local face number before combining glyphs.
  bool Owns(const Glyph& glyph) const noexcept {
    return glyph.face == index_ && glyph.pictureAt >= base_ && glyph.pictureAt - base_ <= bytes_.size() &&
           From(glyph.pictureAt).data() == glyph.picture.data();
  }

  // The bytes of the image from `at`, which the caller has checked are among
  // the face's own.
  std::span<const std::uint8_t> From(std::size_t at) const noexcept { return bytes_.subspan(at - base_); }

  std::span<const std::uint8_t> record_;  // The face's 48 bytes.
  std::size_t index_ = 0;                 // Which of the image's faces.
  // The part of the image that this face can read, and where in the image that
  // part begins: all of it from 0, or the face's own stretch.
  std::span<const std::uint8_t> bytes_;
  std::size_t base_ = 0;
  bool held_ = false;
  mutable std::uint32_t steps_ = 0;
};

// An image of faces.
class FontImage {
 public:
  // The most faces an image may have: Open() rejects an image with more.
  static constexpr std::size_t kMostFaces = 1024;
  // The most faces of outlines it may have, likewise.
  static constexpr std::size_t kMostOutlineFaces = 64;
  // The most faces, of both kinds together, that an image opened through a
  // core::ByteMap holds at once.
  static constexpr std::size_t kMostHeld = 16;

  FontImage() noexcept = default;
  ~FontImage() { Close(); }
  FontImage(const FontImage&) = delete;
  FontImage& operator=(const FontImage&) = delete;

  // Opens `image` as the fonts image. It reads the bytes in place, and they
  // must stay there for as long as any of its faces are in use. Every face is
  // held from the start.
  [[nodiscard]] FontStatus Open(std::span<const std::uint8_t> image) noexcept;
  // Opens the bytes of `map` as the fonts image, and keeps only its header and
  // its tables of faces, lines and optional checksum readable: at most 62,292 bytes including family records.
  // `map` must outlast the image, or its Close().
  [[nodiscard]] FontStatus Open(core::ByteMap& map) noexcept;
  // Releases everything that the image has made readable. The image is then not
  // open.
  void Close() noexcept;
  FontStatus Status() const noexcept { return status_; }

  // The layout identity written by bn-font, absent in older images and when
  // closed. Reading it neither maps glyphs nor verifies the image's contents.
  std::optional<std::uint32_t> LayoutChecksum() const noexcept;

  // Makes `face`'s tables and pictures readable, so that it has glyphs. True if
  // they are readable, as they always are in an image opened as a span. False,
  // with nothing changed, if `face` is not a face of this image, if kMostHeld
  // other faces are held, or if there is no room for its stretch of the image.
  // A face found again while it is held is held when it is found.
  [[nodiscard]] bool Hold(Face& face) noexcept;
  // The same, for a face of outlines: its tables and its outlines.
  [[nodiscard]] bool Hold(OutlineFace& face) noexcept;
  // Releases every held face. After this, do not use their glyphs or the faces
  // themselves: find the faces again. It does nothing in an image opened as a
  // span.
  void ReleaseFaces() noexcept;
  // How many faces are held, and how many bytes of the image they occupy; 0 of
  // both in an image opened as a span.
  std::size_t Held() const noexcept { return held_; }
  std::size_t HeldBytes() const noexcept;
  // The `length` bytes of the image from `at`, if they are readable: any bytes
  // of an image opened as a span, and otherwise only those of a held face.
  // Empty if not. The caller uses it to read a picture again from
  // Glyph::pictureAt.
  std::span<const std::uint8_t> Bytes(std::size_t at, std::size_t length) const noexcept;

  std::size_t Faces() const noexcept { return faces_; }
  // Face `index`, in the image's order.
  Face FaceAt(std::size_t index) const noexcept;
  // The single face whose picture data contains the whole nonempty
  // span, or an invalid face. Reads only the directory, even on a map.
  Face FaceForPicture(std::size_t at, std::size_t length) const noexcept;
  // The face of `role` and `style` at `size` pixels, if the image has it;
  // otherwise an invalid face.
  Face Find(FaceRole role, std::uint8_t style, std::uint16_t size) const noexcept;
  // The face of `role` nearest to `style` at `size`: the style itself if the
  // image has it; otherwise bold italic falls back to bold and then italic, and
  // either falls back to regular. An invalid face if there is no face of `role`
  // at `size`.
  Face Nearest(FaceRole role, std::uint8_t style, std::uint16_t size) const noexcept;

  // Whether the image records where its faces' fonts draw their lines.
  bool HasLines() const noexcept { return lines_; }
  // Where `face`'s font draws its lines, whether the face is held or not. Lines
  // with thickness 0 if the image does not record them, or if `face` is not a
  // face of this image.
  FaceLines Lines(const Face& face) const noexcept;

  // How many faces of outlines the image has, and face `index` of them.
  std::size_t OutlineFaces() const noexcept { return outlineFaces_; }
  OutlineFace OutlinesAt(std::size_t index) const noexcept;
  // The outlines of `role` and `style`, if the image has them; and those of
  // `role` nearest to `style`, chosen as Nearest() chooses a face. An invalid
  // face otherwise.
  OutlineFace FindOutlines(FaceRole role, std::uint8_t style) const noexcept;
  OutlineFace NearestOutlines(FaceRole role, std::uint8_t style) const noexcept;

 private:
  // A held face: which face it is (a face of outlines is numbered after the
  // last face), its stretch of the image, and where in the image the stretch
  // begins.
  struct HeldFace {
    std::size_t index = 0;
    std::span<const std::uint8_t> bytes;
    std::size_t base = 0;
  };

  // Makes the stretch of the image from `begins` to `ends` readable for the
  // face with that number, or finds that it is already held, and writes the
  // stretch into `bytes` and `base`.
  bool HoldStretch(std::size_t index, std::uint64_t begins, std::uint64_t ends, std::span<const std::uint8_t>& bytes,
                   std::size_t& base) noexcept;
  // The record of face of outlines `index`.
  std::span<const std::uint8_t> OutlineRecord(std::size_t index) const noexcept;
  // Whether `face` is face `face.index_` of this image.
  bool Owns(const Face& face) const noexcept;

  friend class FontCatalog;
  // A view into head_, empty for images without names.
  std::span<const std::uint8_t> familyTable_;
  // The mapped header and tables, or the whole image when opened as a span.
  std::span<const std::uint8_t> head_;
  core::ByteMap* map_ = nullptr;  // Null in an image opened as a span.
  std::array<HeldFace, kMostHeld> heldFaces_{};
  std::size_t held_ = 0;
  std::size_t faces_ = 0;
  std::size_t outlineFaces_ = 0;
  FontStatus status_ = FontStatus::kNotOpen;
  bool lines_ = false;
};

// These identities are local to a catalog. Each role may have several
// families. Number zero is the one an ordinary image supplies for that role.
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

// A view of one open image. The caller can label each record with a family
// number, in image order (bitmap faces, then outlines). Without an override,
// use the image's family table or zero for older images. An override of the
// wrong length matches nothing.
// The image and the table must stay in place and unchanged. Holding and
// releasing the image's faces does not change their identities.
class FontCatalog {
 public:
  explicit FontCatalog(const FontImage& image, std::span<const std::uint8_t> families = {}) noexcept
      : image_(image), families_(families) {}

  // Reading families in image order within each role. Old images have at
  // most one per role, with an empty name. A missing preference selects zero.
  std::uint8_t Count(FaceRole kind) const noexcept;
  std::string_view Name(FamilyId family) const noexcept;
  FamilyId Preferred(FaceRole kind, std::string_view name) const noexcept;

  Face Find(FaceId id, std::uint16_t size) const noexcept;
  Face Nearest(FaceId id, std::uint16_t size) const noexcept;
  OutlineFace FindOutlines(FaceId id) const noexcept;
  OutlineFace NearestOutlines(FaceId id) const noexcept;

  // The nearest size with an applicable style, smaller first on a tie.
  // Zero if the family has no such face.
  std::uint16_t NearestSize(FaceId id, std::uint16_t size) const noexcept;
  // The image's layout checksum cannot identify a separate family table.
  std::optional<std::uint32_t> LayoutChecksum() const noexcept {
    return families_.empty() ? image_.LayoutChecksum() : std::nullopt;
  }

  // The smallest regular sizes in ascending order, up to the room in sizes.
  std::size_t Sizes(FamilyId family, std::span<std::uint16_t> sizes) const noexcept;

 private:
  bool Matches(std::size_t index, FamilyId family, FaceRole kind) const noexcept;
  const FontImage& image_;
  std::span<const std::uint8_t> families_;
};

}  // namespace bn::draw
