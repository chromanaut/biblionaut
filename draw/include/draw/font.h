#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "core/byte_map.h"

// The fonts image: every face the firmware draws text in, at every size it
// draws it, in one run of bytes that is read where it lies. On the device it
// is the flash partition called `fonts`, mapped into the processor's
// address space; on the desktop it is a file read into memory. `bn-font`
// (tools/font) makes it from font files.
//
// A face is one role (serif, sans, monospace, or the fallback for what the
// others lack), one style (regular, italic, bold, bold italic) and one size
// in pixels. Each has its metrics, a table from code points to glyphs, a
// record for each glyph, and the glyphs' pictures. Glyph 0 of a face is
// what is drawn for a character it has no glyph for.
//
// A face may kern: bring two of its glyphs that follow one another closer
// together, or set them further apart, than their advances would. Its
// glyphs are put in classes for that, twice over. Those that kern alike
// with whatever follows them are one class as the first of two, and those
// that kern alike after whatever comes before them are one class as the
// second; and the face has a table with a number for each class of the one
// kind and each of the other. A glyph that never kerns as the first of two
// is of class 0 there, and likewise as the second, and the table has
// nothing for class 0.
//
// A face may have ligatures: a glyph it draws in place of two or three of
// its glyphs that follow one another, as one for an f and an i. It has a
// list of them, each the glyphs it is made of and the glyph that stands for
// them, which is a glyph of the face like any other: it may be some
// character's own, or one that no character has, which has a number after
// those of the characters' glyphs; and it kerns by its own classes. Which
// glyphs a face joins is its font's affair, and nothing here knows of any
// letters.
//
// The image is not trusted. Opening it looks at its header and its table of
// faces, and nothing else; whatever a face's tables hold, finding a glyph
// looks at no more than kMostSteps of them, reads nothing outside the image,
// and gives a picture that lies wholly inside it, or no glyph.
//
// An image may have outlines besides: for a role and a style, the shapes of
// some of its font's glyphs as the font draws them, at no size. They are
// for letters far larger than text is read at, a capital that stands
// beside several lines of a paragraph, which are filled when they are
// wanted (draw/letter.h) and of which no picture is kept at every size they
// might be. Such a face of outlines has its font's measures in the font's
// own units, a table from code points to glyphs as a face has, and for each
// glyph how far it moves the pen and its outline (draw/outline.h says how
// an outline is written). Which glyphs have outlines is `bn-font`'s affair.
// An image made before there were any has none, and a reader that knows
// nothing of them reads an image that has them as it would without.
//
// An image may say where each face's font draws an underline and a line
// through its text, a strike-out, in pixels at the face's size: the top of
// each line, from the OpenType font's tables `post` and `OS/2`, and how
// thick it is, as `bn-font` put them to whole pixels. An image made before
// there were any has none, and a reader that knows nothing of them reads an
// image that has them as it would without.
//
// An image can be opened where all of it can be read at once, as a span of
// bytes, or through a core::ByteMap, for a device that has not the address
// space to map the whole of an image. Opened so, only its header and its
// tables of faces, of both kinds, and of their lines are kept readable. A
// face says its role, style, size, metrics and lines from the first, and has
// glyphs once it is held
// (FontImage::Hold()), which makes readable the one stretch of the image
// that has its tables, kerning and ligatures among them, and its pictures:
// `bn-font` writes a face's together, and an image that scatters them asks
// for more than may be had. So the faces a page is set in are held, and
// given up for the next page's.
//
// The layout, whose numbers are little-endian:
//
//   header, 16 bytes:
//     "BNFN"
//     version         2: an image of another version is not read
//     0
//     faces     (2)   how many faces there are
//     bytes     (4)   how long the image is
//     outlines  (2)   how many faces of outlines there are
//     lines     (2)   how many faces have a record of their lines: all of
//                     them, or none
//   a record for each face, 48 bytes, in no particular order:
//     role            0 serif, 1 sans, 2 monospace, 3 fallback
//     style           bit 0: bold; bit 1: italic
//     size      (2)   the size it was drawn at: pixels to the em
//     ascent    (2)   pixels from the baseline up to the top of the tallest
//                     letters, as the font gives it
//     descent   (2)   pixels from the baseline down to the bottom of the
//                     lowest, as the font gives it
//     line      (2)   pixels from one baseline to the next
//     x-height  (2)   pixels from the baseline to the top of an x
//     ranges    (4)   how many ranges of code points the face has,
//     at        (4)   and where the first is, from the image's start
//     glyphs    (4)   how many glyphs it has,
//     at        (4)   and where the first glyph's record is
//     pictures  (4)   where its pictures begin,
//     bytes     (4)   and how many bytes they take
//     kerning   (4)   where its table of kerning begins,
//     firsts          how many classes its glyphs are in as the first of
//                     two that kern, the class of those that do not left
//                     out,
//     seconds         and how many as the second: 0 of both for a face
//                     with no kerning
//     ligatures       how many ligatures it has,
//     moves           1 if its glyphs' records say how far their sides were
//                     moved, and are 14 bytes each; 0 if they say nothing
//                     of it, and are 12, as in a face none of whose glyphs
//                     had its stems lined up or its sides moved
//     at        (4)   and where the first ligature is
//   a range, 12 bytes: code points that have glyphs one after another
//     first     (4)   the first code point
//     count     (4)   how many
//     glyph     (4)   the glyph of the first
//   ranges are in order of their first code point, and do not overlap.
//   a glyph's record, 12 bytes, or 14 in a face that says its moves:
//     advance   (2)   how far it moves the pen, in quarters of a pixel
//     width           its picture's width in pixels,
//     height          and height
//     left            pixels from the pen to the picture's left edge
//     top             pixels from the baseline up to the picture's top row
//     first           its class as the first of two glyphs that kern: 0
//                     if it never does, and 1 and up otherwise
//     second          its class as the second of two, likewise
//     picture   (4)   where its picture begins, from the face's pictures
//   and in a face that says its moves:
//     left moved      how far `bn-font` moved the glyph's left side across
//                     to line its stems up with the pixels, in 64ths of a
//                     pixel, signed (tools/font/stems.h): 0 for a glyph
//                     whose stems it did not line up
//     right moved     and its right side, likewise
//   A face of a font whose letters are all one width says no moves, and so
//   keeps them so (layout/face_measure.h).
//   a table of kerning: for each class of first glyphs from 1 up, in order,
//   a signed byte for each class of second glyphs from 1 up: how much
//   further on the second is set, in quarters of a pixel. Less than nothing
//   brings the two together.
//   a ligature, 8 bytes:
//     first     (2)   the glyphs it is made of, as they follow one another:
//     second    (2)   the first two,
//     third     (2)   and the third, or 0 for a ligature of two
//     glyph     (2)   the glyph that is drawn in their place
//   where a ligature of three begins as one of two does, whichever comes
//   first in the list is the one that is made: `bn-font` keeps the order
//   the font tries its own in.
//   a picture: its rows from the top, each pixel two bits, the first pixel
//   in the highest two bits of the first byte, rows following on with no
//   gap, the last byte filled out with nothing: 0 is paper, 3 full ink.
//   after the faces' records, a record for each face of outlines, 36 bytes,
//   in no particular order:
//     role            as a face's
//     style           as a face's
//     units     (2)   how many of the font's units an em is: everything of
//                     the face is in them
//     ascent    (2)   units from the baseline up to the top of the tallest
//                     letters, as the font gives it
//     descent   (2)   units from the baseline down to the bottom of the
//                     lowest, as the font gives it
//     capitals  (2)   units from the baseline to the top of a capital
//     x-height  (2)   units from the baseline to the top of an x
//     ranges    (4)   how many ranges of code points it has,
//     at        (4)   and where the first is: ranges as a face's, the glyphs
//                     numbered from 0
//     glyphs    (4)   how many glyphs it has,
//     at        (4)   and where the first glyph's record is
//     outlines  (4)   where its outlines begin,
//     bytes     (4)   and how many bytes they take
//   a record of a glyph that has an outline, 8 bytes:
//     advance   (2)   how far it moves the pen, in units
//     bytes     (2)   how long its outline is: none, for a glyph with
//                     nothing to draw
//     outline   (4)   where its outline begins, from the face's outlines
//   after the records of faces of outlines, a record of the lines of each
//   face, in the order of the faces, 8 bytes:
//     underline (2)   pixels from the baseline up to the top of the
//                     underline, signed: less than nothing is below it
//     thickness (2)   how many pixels thick it is: 0 for a face whose font
//                     says nothing of one
//     strike    (2)   pixels from the baseline up to the top of the
//                     strike-out, signed
//     thickness (2)   likewise

namespace bn::draw {

// How opening an image has gone.
enum class FontStatus : std::uint8_t {
  kOk = 0,
  kNotOpen,   // Open() has not been called.
  kBadImage,  // The bytes are not a fonts image, or say things outside it.
  kNoRoom,    // Its header and table of faces could not be had to read.
};

// The name of a status, for diagnostics: "ok", "not open", ...
const char* FontStatusName(FontStatus status) noexcept;

enum class FaceRole : std::uint8_t {
  kSerif = 0,
  kSans = 1,
  kMono = 2,
  kFallback = 3,
};

// A face's style, as bits.
inline constexpr std::uint8_t kBold = 1;
inline constexpr std::uint8_t kItalic = 2;

// The character a face may have its small capital of a as, and those of b
// to z after it in order, to U+F77A: where the Adobe Glyph List has small
// capitals A to Z (`Asmall` to `Zsmall`). `bn-font` draws a face's own
// small capitals there where it is asked to (tools/font/small_capitals.h),
// and the measure draws them in place of small letters in text set in small
// capitals (layout/face_measure.h).
inline constexpr std::uint32_t kFirstSmallCapital = 0xF761;

// The character a face may have its old-style figure of 0 as, and those of
// 1 to 9 after it in order, to U+F739: where the Adobe Glyph List has them
// (`zerooldstyle` to `nineoldstyle`). `bn-font` draws a face's own
// old-style figures there where it is asked to (tools/font/small_capitals.h),
// and the measure draws them in place of figures in text set with old-style
// figures (layout/face_measure.h).
inline constexpr std::uint32_t kFirstOldstyleFigure = 0xF730;

// One glyph, as a face has it.
struct Glyph {
  std::uint32_t index = 0;    // Which of the face's glyphs.
  std::uint16_t advance = 0;  // Quarters of a pixel.
  std::uint8_t width = 0;     // Its picture's size in pixels.
  std::uint8_t height = 0;
  std::int8_t left = 0;                   // Pixels from the pen to the picture's left edge,
  std::int8_t top = 0;                    // and from the baseline up to its top row.
  std::span<const std::uint8_t> picture;  // Inside the image; empty for a glyph with nothing to draw.
  std::uint32_t pictureAt = 0;            // Where in the image the picture begins, from the image's start.
  // Its classes for kerning, as the first of two glyphs and as the second:
  // 0 for one that does not kern. They mean something to its own face only,
  // which is `face` of the image's faces.
  std::uint8_t kernFirst = 0;
  std::uint8_t kernSecond = 0;
  std::uint16_t face = 0;
  // How far its picture's left side and its right were moved across from
  // where its outline puts them, to line its stems up with the pixels, in
  // 64ths of a pixel: what the pen's step from it to the next glyph takes
  // in (layout/face_measure.h).
  std::int8_t leftMoved = 0;
  std::int8_t rightMoved = 0;

  // How much ink pixel (x, y) of the picture has: 0 for none, 3 for full.
  // The pixel has to be inside the picture.
  std::uint8_t Ink(std::uint32_t x, std::uint32_t y) const noexcept {
    const std::uint32_t bit = ((y * width) + x) * 2;
    return static_cast<std::uint8_t>((std::uint32_t{picture[bit / 8]} >> (6U - (bit % 8))) & 3U);
  }
};

// The bytes a picture `width` by `height` takes.
constexpr std::size_t PictureBytes(std::uint32_t width, std::uint32_t height) noexcept {
  return ((std::size_t{width} * height * 2) + 7) / 8;
}

// Where a face's font draws an underline and a strike-out, in pixels at the
// face's size: the top of each line, up from the baseline (an underline's
// is below it, and so less than nothing), and how thick it is. A line 0
// thick is one the image does not say: an image made before there were
// lines says none, and a font may say nothing of one. The image is not
// trusted: the numbers are what its bytes say, whatever they are.
struct FaceLines {
  std::int16_t underline = 0;
  std::uint16_t underlineThickness = 0;
  std::int16_t strikeout = 0;
  std::uint16_t strikeoutThickness = 0;
};

// One glyph of a face of outlines.
struct OutlineGlyph {
  std::uint32_t index = 0;    // Which of the face's glyphs.
  std::uint16_t advance = 0;  // In the face's units.
  // Its outline, inside the image, as draw/outline.h reads one; empty for a
  // glyph with nothing to draw.
  std::span<const std::uint8_t> outline;
};

// The outlines an image has for one role and style. Has to be used as a
// Face is: while the image's bytes are where they were, and its glyphs only
// until the image's faces are released.
class OutlineFace {
 public:
  // The most steps finding a glyph takes: looking at a range is a step.
  static constexpr std::uint32_t kMostSteps = 33;

  OutlineFace() noexcept = default;

  bool Valid() const noexcept { return !record_.empty(); }
  // Whether its tables and outlines can be read: as a Face's are.
  bool Held() const noexcept { return held_; }

  FaceRole Role() const noexcept;
  std::uint8_t Style() const noexcept;
  // How many units an em is: never none, in a face that is one.
  std::uint16_t Units() const noexcept;
  std::int16_t Ascent() const noexcept;
  std::int16_t Descent() const noexcept;
  std::uint16_t CapHeight() const noexcept;
  std::uint16_t XHeight() const noexcept;
  std::uint32_t Glyphs() const noexcept;

  // The glyph for `codePoint`, into `glyph`. False if the face has no
  // outline for it, or what its tables say of it is not to be had from the
  // image.
  bool Find(std::uint32_t codePoint, OutlineGlyph& glyph) const noexcept;
  // Glyph `index`. False as Find() is.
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

// One face of an image. Has to be used only while the image's bytes are
// where they were when it was found, and its glyphs only until the image's
// faces are released.
class Face {
 public:
  // The most steps finding a glyph takes: looking at a range is a step.
  static constexpr std::uint32_t kMostSteps = 33;

  Face() noexcept = default;

  // Whether this is a face. One that is not has no glyphs.
  bool Valid() const noexcept { return !record_.empty(); }
  // Whether its tables and pictures can be read. A face of an image opened
  // as a span always is; one of an image opened through a core::ByteMap is
  // once FontImage::Hold() has been given it. A face that is not held has
  // its metrics and no glyphs.
  bool Held() const noexcept { return held_; }

  FaceRole Role() const noexcept;
  std::uint8_t Style() const noexcept;
  std::uint16_t Size() const noexcept;
  std::int16_t Ascent() const noexcept;
  std::int16_t Descent() const noexcept;
  std::uint16_t LineHeight() const noexcept;
  std::uint16_t XHeight() const noexcept;
  std::uint32_t Glyphs() const noexcept;

  // The glyph for `codePoint`, into `glyph`. False if the face has none, or
  // what its tables say of it is not to be had from the image.
  bool Find(std::uint32_t codePoint, Glyph& glyph) const noexcept;
  // Glyph `index`. False as Find() is.
  bool GlyphAt(std::uint32_t index, Glyph& glyph) const noexcept;
  // What is drawn for a character the face has no glyph for: glyph 0.
  bool Missing(Glyph& glyph) const noexcept { return GlyphAt(0, glyph); }

  // How much further on `second` is set when it follows `first`, than the
  // advance of `first` puts it: in quarters of a pixel, and less than
  // nothing when the two are brought together. Nothing unless both are
  // glyphs this face gave, and it kerns the two. It reads one byte of the
  // image.
  std::int8_t Kern(const Glyph& first, const Glyph& second) const noexcept;
  // How many classes its glyphs are in for kerning, as the first of two and
  // as the second, and how many bytes its table is: 0 of each for a face
  // that does not kern.
  std::uint8_t KernFirsts() const noexcept;
  std::uint8_t KernSeconds() const noexcept;
  std::size_t KerningBytes() const noexcept { return std::size_t{KernFirsts()} * KernSeconds(); }

  // The glyph the face draws in place of the first two or three of
  // `glyphs`, which follow one another in a line, if it has a ligature of
  // them: into `ligature`, and how many glyphs it stands for. 0, with
  // `ligature` left as it was, if it has none of them, if there are fewer
  // than two, if the first two are not both glyphs this face gave, or if
  // the glyph its list names cannot be had. The first of its ligatures that
  // fits is the one made. It looks at each of them once at the most: 255,
  // whatever the image holds.
  std::size_t Ligature(std::span<const Glyph> glyphs, Glyph& ligature) const noexcept;
  // How many ligatures it has.
  std::uint8_t Ligatures() const noexcept;
  // A mark for the glyphs that begin a ligature, for whoever goes through
  // many glyphs and would not go through the list for each: bit n is set if
  // a glyph whose number is n more than a multiple of 64 begins one. So a
  // glyph whose bit is not set begins none, and one whose bit is set may.
  // It goes through the list once. Nothing is set for a face that is not
  // held.
  std::uint64_t LigatureFirsts() const noexcept;

  // How many steps the last Find() took.
  std::uint32_t LastSteps() const noexcept { return steps_; }

 private:
  friend class FontImage;
  Face(std::span<const std::uint8_t> record, std::size_t index) noexcept : record_(record), index_(index) {}

  // The bytes of the image from `at`, which whoever asks has seen to be
  // among the face's own.
  std::span<const std::uint8_t> From(std::size_t at) const noexcept { return bytes_.subspan(at - base_); }

  std::span<const std::uint8_t> record_;  // The face's 48 bytes.
  std::size_t index_ = 0;                 // Which of the image's faces.
  // What can be read of the image for this face, and where in the image
  // that begins: all of it from 0, or the face's own stretch.
  std::span<const std::uint8_t> bytes_;
  std::size_t base_ = 0;
  bool held_ = false;
  mutable std::uint32_t steps_ = 0;
};

// An image of faces.
class FontImage {
 public:
  // The most faces an image may have: one that says more is refused.
  static constexpr std::size_t kMostFaces = 1024;
  // The most faces of outlines it may have, likewise.
  static constexpr std::size_t kMostOutlineFaces = 64;
  // The most faces of an image opened through a core::ByteMap that are
  // held at once, of both kinds together.
  static constexpr std::size_t kMostHeld = 16;

  FontImage() noexcept = default;
  ~FontImage() { Close(); }
  FontImage(const FontImage&) = delete;
  FontImage& operator=(const FontImage&) = delete;

  // Takes `image` as the fonts image. Its bytes are used where they lie,
  // and have to stay there for as long as faces of it are used. Every face
  // is held from the first.
  [[nodiscard]] FontStatus Open(std::span<const std::uint8_t> image) noexcept;
  // Takes the bytes of `map` as the fonts image, and keeps readable only
  // its header and its tables of faces and of their lines: 59,664 bytes at
  // the most. `map` has to outlast the image, or its Close().
  [[nodiscard]] FontStatus Open(core::ByteMap& map) noexcept;
  // Gives up everything the image has readable. It is then not open.
  void Close() noexcept;
  FontStatus Status() const noexcept { return status_; }

  // Has `face`'s tables and pictures readable, so that it has glyphs. True
  // if they are: as they always are in an image opened as a span. False if
  // `face` is not a face of this image, if kMostHeld others are held, or if
  // there is no room for its stretch of the image, and then nothing has
  // changed. A face found again while it is held is held as found.
  [[nodiscard]] bool Hold(Face& face) noexcept;
  // The same, of a face of outlines: its tables and its outlines.
  [[nodiscard]] bool Hold(OutlineFace& face) noexcept;
  // Gives up every face held. Their glyphs, and the faces themselves, have
  // not to be used afterwards: find the faces again. Nothing in an image
  // opened as a span.
  void ReleaseFaces() noexcept;
  // How many faces are held, and how many bytes of the image they come to;
  // 0 of both in an image opened as a span.
  std::size_t Held() const noexcept { return held_; }
  std::size_t HeldBytes() const noexcept;
  // The `length` bytes of the image from `at`, if they are readable: any of
  // an image opened as a span, and those of a held face otherwise. Empty if
  // not. It is how a picture is had again from Glyph::pictureAt.
  std::span<const std::uint8_t> Bytes(std::size_t at, std::size_t length) const noexcept;

  std::size_t Faces() const noexcept { return faces_; }
  // Face `index`, in the order the image has them.
  Face FaceAt(std::size_t index) const noexcept;
  // The face of `role` and `style` at `size` pixels, if the image has it;
  // a face that is not one otherwise.
  Face Find(FaceRole role, std::uint8_t style, std::uint16_t size) const noexcept;
  // The face of `role` nearest to `style` at `size`: the style itself if
  // the image has it, and otherwise bold italic gives way to bold and then
  // italic, and either to regular. A face that is not one if there is none
  // of `role` at `size`.
  Face Nearest(FaceRole role, std::uint8_t style, std::uint16_t size) const noexcept;

  // Whether the image says where its faces' fonts draw their lines.
  bool HasLines() const noexcept { return lines_; }
  // Where `face`'s font draws its lines, held or not. Lines 0 thick if the
  // image says nothing of them, or `face` is not a face of this image.
  FaceLines Lines(const Face& face) const noexcept;

  // How many faces of outlines the image has, and face `index` of them.
  std::size_t OutlineFaces() const noexcept { return outlineFaces_; }
  OutlineFace OutlinesAt(std::size_t index) const noexcept;
  // The outlines of `role` and `style`, if the image has them; and those
  // of `role` nearest to `style`, as Nearest() finds a face. A face that is
  // not one otherwise.
  OutlineFace FindOutlines(FaceRole role, std::uint8_t style) const noexcept;
  OutlineFace NearestOutlines(FaceRole role, std::uint8_t style) const noexcept;

 private:
  // A face held: which (a face of outlines having the number after the
  // last face's), the stretch of the image that is its, and where in the
  // image the stretch begins.
  struct HeldFace {
    std::size_t index = 0;
    std::span<const std::uint8_t> bytes;
    std::size_t base = 0;
  };

  // Has the stretch of the image from `begins` to `ends` readable for the
  // face of that number, or finds it held already: into `bytes` and `base`.
  bool HoldStretch(std::size_t index, std::uint64_t begins, std::uint64_t ends, std::span<const std::uint8_t>& bytes,
                   std::size_t& base) noexcept;
  // The record of face of outlines `index`.
  std::span<const std::uint8_t> OutlineRecord(std::size_t index) const noexcept;
  // Whether `face` is face `face.index_` of this image.
  bool Owns(const Face& face) const noexcept;

  // The header and the tables of faces and of their lines; in an image
  // opened as a span, all of the image.
  std::span<const std::uint8_t> head_;
  core::ByteMap* map_ = nullptr;  // Null in an image opened as a span.
  std::array<HeldFace, kMostHeld> heldFaces_{};
  std::size_t held_ = 0;
  std::size_t faces_ = 0;
  std::size_t outlineFaces_ = 0;
  FontStatus status_ = FontStatus::kNotOpen;
  bool lines_ = false;
};

}  // namespace bn::draw
