#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

#include "draw/font.h"
#include "layout/book_shaper.h"
#include "layout/file_capital.h"
#include "layout/paragraph_setter.h"
#include "layout/reading_choices.h"

namespace bn::layout {

class GlyphRun;

class RunFaceSource;

// Measures text in the faces of a fonts image (draw/font.h) for the paragraph
// setter, and supplies the glyphs for drawing it. docs/fonts.md (Reading the
// image) explains the rules for kerning, ligatures, and line ends.
//
// First hold the faces (draw::FontImage::Hold()), and assign each of the
// setter's styles a face, and a fallback face for the characters that the face
// lacks. If you release the faces, hold and set them again, because the measure
// keeps values that it read from them.
//
// Widths are in units of 1/kUnitsToAPixel pixel, and each is a whole number of
// pixels. To draw text as wide as Measure() reports, use LinePlacer. It walks
// each stretch, the part of a word that is in one style, with a GlyphRun, and
// moves the pen by PenStep().
//
// With a RunFaceSource, the measure can also use faces from font files, and
// words that a BookShaper shaped (docs/face-setting.md).
//
// Used by one task.
class FaceMeasure final : public TextMeasure {
 public:
  // The number of styles, which are numbered from 0. One word can use all of
  // them.
  static constexpr std::size_t kMostStyles = ParagraphSetter::kMaxStyles;
  // The most glyphs that Measure() examines for a cut inside a ligature. It
  // lays out the text after the cut separately, until the glyphs match those of
  // the whole stretch again. If they do not match within this limit, which
  // requires a word such as a long row of f's, the width after the cut is too
  // large.
  static constexpr std::size_t kMostGlyphsApart = 8;

  // Sets the source of faces in font files. It must outlive this measure.
  void UseRunFaces(RunFaceSource& source) noexcept { source_ = &source; }
  RunFaceSource* RunFaces() const noexcept { return source_; }
  // Makes text in `style` use the source's face `id` at `pixels` pixels, and
  // the face from SetFace() only if the source cannot supply the text. `family`
  // is the key of the book's own font for the BookShaper, or 0. Call this after
  // SetFace(), which removes the setting. Without a source, it has no effect.
  void SetRunFace(std::uint16_t style, draw::FaceId id, std::uint16_t pixels, std::uint32_t family = 0) noexcept;
  // Returns the source's shaper, or null.
  BookShaper* Shaper() const noexcept;
  // Returns `text` as the shaper shaped it, with bitmaps if `draw` is true. The
  // result is not ready if the shaper does not handle the text, or if `style`
  // has letter spacing or no face from SetRunFace(). It is valid until the next
  // call.
  ShapedWord Shape(std::uint16_t style, std::string_view text, bool draw) const noexcept;
  // Returns how many pixels a space in `style` moves the pen.
  std::uint16_t SpaceStep(std::uint16_t style) const noexcept;
  // Returns the measure to use for `text` in `style`. If the source supplies
  // the whole text, this is a measure with the source's faces, which the next
  // request to the source changes. Otherwise, it is this measure.
  const FaceMeasure& ForText(std::uint16_t style, std::string_view text) const noexcept;

  // Sets the face of `style`. A style without a face uses the face, the
  // fallback, and the rise of style 0.
  void SetFace(std::uint16_t style, draw::Face face) noexcept;
  // Sets the fallback face of every style, or of one style. A page with text in
  // several sizes needs the fallback at the size of each style.
  void SetFallback(draw::Face face) noexcept;
  void SetFallback(std::uint16_t style, draw::Face face) noexcept;
  draw::Face FaceOf(std::uint16_t style) const noexcept;
  draw::Face FallbackOf(std::uint16_t style) const noexcept;
  // Sets how many pixels above the line's baseline to draw text in `style`, or
  // below it if the number is negative. The default is 0. The rise does not
  // change any width. RiseOf() returns 0 for a style from PictureStyle().
  void SetRise(std::uint16_t style, std::int16_t pixels) noexcept;
  std::int16_t RiseOf(std::uint16_t style) const noexcept;
  // Sets whether text in `style` uses small capitals for the letters a to z. If
  // the face has no small capitals at all, the measure uses full capitals. If
  // the face only lacks the small capital of one letter, that letter stays as
  // written. The setting does not depend on the style's face.
  void SetSmallCapitals(std::uint16_t style, bool small) noexcept;
  bool SmallCapitalsOf(std::uint16_t style) const noexcept;
  // Sets whether text in `style` uses old-style figures for 0 to 9. A figure
  // that the face lacks in this form stays as written.
  void SetOldstyleFigures(std::uint16_t style, bool oldstyle) noexcept;
  bool OldstyleFiguresOf(std::uint16_t style) const noexcept;

  // Sets how many pixels to add after each character, space, and hyphen in
  // `style`. A negative number moves them closer together. The default is 0.
  // Letters in a style with letter spacing form no ligatures.
  void SetLetterSpacing(std::uint16_t style, std::int16_t pixels) noexcept;
  std::int16_t LetterSpacingOf(std::uint16_t style) const noexcept {
    return style < kMostStyles ? letterSpacings_[style] : std::int16_t{0};
  }

  // Writes the glyph of `codePoint` in `style`, outside any ligature, to
  // `glyph`. It comes from the style's face, or else from the fallback face, or
  // else it is the face's glyph for a missing character. Returns false if the
  // character is not drawn (Drawn()), or if there is no glyph for it at all.
  bool GlyphFor(std::uint16_t style, std::uint32_t codePoint, draw::Glyph& glyph) const noexcept;
  // Writes the glyph of the hyphen at a line's end to `glyph`: U+2010, or the
  // hyphen-minus if the face lacks it. Returns false if there is no glyph.
  bool HyphenGlyph(std::uint16_t style, draw::Glyph& glyph) const noexcept;
  // Writes the ligature that replaces the first glyphs of `glyphs`, which are
  // consecutive in `style`, to `ligature`. Returns how many glyphs it replaces,
  // or 0 if they form no ligature.
  std::size_t Join(std::uint16_t style, std::span<const draw::Glyph> glyphs, draw::Glyph& ligature) const noexcept;
  // Returns a bitmask of the glyphs that may begin a ligature in `style`, for
  // the style's face and its fallback together (draw::Face::LigatureFirsts()).
  // A glyph whose bit is not set begins no ligature.
  std::uint64_t JoinMarks(std::uint16_t style) const noexcept {
    return LetterSpacingOf(style) != 0 ? 0 : KeptFor(style).firsts;
  }
  // Returns whether any glyphs in `style` may form a ligature.
  bool Joins(std::uint16_t style) const noexcept { return JoinMarks(style) != 0; }

  // The units of a width in one pixel.
  static constexpr std::uint16_t kUnitsToAPixel = 4;
  // The most pixels a width can hold.
  static constexpr std::uint16_t kMostPixels = 0xFFFF / kUnitsToAPixel;
  // The units of draw::Glyph::leftMoved and rightMoved in one pixel.
  static constexpr std::int32_t kMovesToAPixel = 64;
  // Returns how many pixels `glyph` moves the pen if no glyph follows it in its
  // stretch, without letter spacing. This is the glyph's advance plus
  // Glyph::rightMoved, which corrects for the alignment of its stems, rounded
  // to the nearest pixel, and at least 0.
  static constexpr std::uint16_t PenStep(const draw::Glyph& glyph) noexcept {
    return Rounded((std::int32_t{glyph.advance} * (kMovesToAPixel / kUnitsToAPixel)) + glyph.rightMoved);
  }
  // Returns the same step plus the letter spacing of `style`, and at least 0.
  std::uint16_t PenStep(std::uint16_t style, const draw::Glyph& glyph) const noexcept {
    return Spaced(PenStep(glyph), LetterSpacingOf(style));
  }
  // Returns how many pixels `glyph` moves the pen if `next` follows it in the
  // same stretch. The step includes the kerning of the two glyphs, which is 0
  // if they are from different faces, and the corrections for the alignment of
  // their stems. The measure adds all of these before it rounds. It then adds
  // the letter spacing of `style`. It omits the spacing before a combining
  // mark, which the placer draws on `glyph`, and between two blank glyphs,
  // which are one gap.
  std::uint16_t PenStep(std::uint16_t style, const draw::Glyph& glyph, const draw::Glyph& next) const noexcept;

  // Passes the start of `text` to the source, which can then measure several
  // words at once.
  void Prefetch(std::string_view text, std::uint16_t style) noexcept override;
  using TextMeasure::Measure;
  void Measure(std::string_view text, std::uint16_t style, std::span<const std::uint8_t> ends,
               std::span<std::uint16_t> widths, std::span<std::uint16_t> hyphens,
               std::span<std::uint16_t> lineEnds) noexcept override;
  std::uint16_t SpaceWidth(std::uint16_t style) noexcept override;

  // Returns false for a character with Unicode's property
  // Default_Ignorable_Code_Point, such as a soft hyphen or a word joiner. Such
  // a character is never drawn and has no width, even if a face has a glyph for
  // it.
  static bool Drawn(std::uint32_t codePoint) noexcept;

  // Returns the total size of the texts passed to Measure(), in bytes.
  std::uint64_t BytesMeasured() const noexcept { return bytesMeasured_; }

 private:
  // Rounds 64ths of a pixel to the nearest pixel, with halves rounded up.
  // Returns 0 for a negative number.
  static constexpr std::uint16_t Rounded(std::int32_t sixtyFourths) noexcept {
    return static_cast<std::uint16_t>((std::max<std::int32_t>(sixtyFourths, 0) + (kMovesToAPixel / 2)) /
                                      kMovesToAPixel);
  }
  // Returns whether a glyph has no pixels, such as the glyph of a space.
  static constexpr bool Blank(const draw::Glyph& glyph) noexcept { return glyph.width == 0 || glyph.height == 0; }
  // Returns `step` plus `spacing` pixels, and at least 0.
  static constexpr std::uint16_t Spaced(std::uint16_t step, std::int16_t spacing) noexcept {
    return static_cast<std::uint16_t>(std::max<std::int32_t>(std::int32_t{step} + spacing, 0));
  }

  // The position of a pen after some glyphs. `pixels` does not include the step
  // of the last glyph, which depends on the next glyph.
  struct Pen {
    std::uint32_t pixels = 0;
    draw::Glyph last;
    bool has = false;  // Whether `last` is a glyph whose step is not in `pixels` yet.
  };

  // Adds `glyph` after the last glyph.
  void Put(Pen& pen, std::uint16_t style, const draw::Glyph& glyph) const noexcept;
  // Adds a character that is not drawn. The measure then adds the step of the
  // last glyph without kerning.
  void PutNothing(Pen& pen, std::uint16_t style) const noexcept;
  // Returns the position after the last glyph if `next` follows it, or if
  // nothing follows it and `next` is null.
  std::uint32_t PenAfter(const Pen& pen, std::uint16_t style, const draw::Glyph* next) const noexcept;
  // Returns the total width of the pieces of `text` before byte `cut`, which is
  // inside a ligature. This is the width of the whole text minus the width of
  // the text from the cut onward. `whole` is the pen after the whole text's
  // glyphs up to and including that ligature, and `rest` walks the glyphs after
  // the ligature.
  std::uint32_t BeforeCut(Pen whole, GlyphRun rest, std::string_view text, std::size_t cut,
                          std::uint16_t style) const noexcept;

  // The hyphen's glyph, and the bitmask of the glyphs that may begin a
  // ligature. The measure looks these up when it first needs them, and keeps
  // them until the caller sets the style's face or fallback.
  struct Kept {
    bool known = false;
    bool hasHyphen = false;
    draw::Glyph hyphen;
    std::uint64_t firsts = 0;
  };
  const Kept& KeptFor(std::uint16_t style) const noexcept;
  // Returns the style whose face, fallback, and kept values `style` uses:
  // `style` itself, or 0 if `style` has no face.
  std::size_t Own(std::uint16_t style) const noexcept;
  // Returns whether the face of style `own` has a small capital of any letter.
  // The first call for a face may search it for every letter.
  bool HasSmallCapitals(std::size_t own) const noexcept;
  enum class Known : std::uint8_t { kUnknown, kNo, kYes };

  draw::LetterForms Forms(std::uint16_t style) const noexcept {
    return {.smallCapitals = SmallCapitalsOf(style), .oldstyleFigures = OldstyleFiguresOf(style)};
  }
  RunFaceSource* source_ = nullptr;
  // Does the work of Measure() for text that needs no shaper, in this measure's
  // faces.
  void MeasureStretch(std::string_view stretch, std::uint16_t style, std::span<const std::uint8_t> ends,
                      std::span<std::uint16_t> widths, std::span<std::uint16_t> hyphens,
                      std::span<std::uint16_t> lineEnds) const noexcept;
  std::array<draw::Face, kMostStyles> faces_{};
  std::array<draw::Face, kMostStyles> fallbacks_{};
  std::array<std::int16_t, kMostStyles> rises_{};
  std::array<std::int16_t, kMostStyles> letterSpacings_{};
  // The flags in forms_.
  static constexpr std::uint8_t kSmallCapitals = 1;
  static constexpr std::uint8_t kOldstyleFigures = 2;
  void SetForm(std::uint16_t style, std::uint8_t form, bool on) noexcept;
  bool HasForm(std::uint16_t style, std::uint8_t form) const noexcept;
  std::array<std::uint8_t, kMostStyles> forms_{};
  mutable std::array<Kept, kMostStyles> kept_{};
  mutable std::array<Known, kMostStyles> smallCapitals_{};
  std::uint64_t bytesMeasured_ = 0;
};

// Supplies FaceMeasure and FaceSetting with faces that are made from font files
// on request, and not stored in the fonts image. docs/face-setting.md explains
// how they use it. The object also holds the temporary measure that
// FaceMeasure::ForText() returns, so that these faces need no extra styles.
class RunFaceSource {
 public:
  // Sets the shaper that FaceMeasure uses. It must outlive this object.
  void UseShaper(BookShaper& shaper) noexcept { shaper_ = &shaper; }
  // Returns the text sizes that the reader can choose for `family`, or an
  // invalid range if the source does not supply it.
  virtual BodyRange BodySizes(draw::FamilyId family) const noexcept = 0;
  // Combines `image`, the checksum of the fonts image, with a checksum of every
  // file and rule of the source that can change a layout.
  virtual std::uint32_t LayoutChecksum(std::uint32_t image) const noexcept = 0;
  // Returns how many requests failed because the source could not read a file or
  // measure its glyphs. Requests for text that the source never supplies do not
  // count. If this is not 0, some text may be laid out in another face, so do
  // not save a page count.
  virtual std::uint32_t Unavailable() const noexcept = 0;
  // Returns the sizes at which the source can supply text, in pixels. They
  // include sizes that the fonts image lacks.
  virtual BodyRange RunSizes() const noexcept = 0;
  // Returns the face that the source uses for `id`: another style of the same
  // family if it has no file for that style.
  virtual draw::FaceId Resolve(draw::FaceId id) const noexcept = 0;
  // Returns the line metrics of a face. Their `height` is 0 on failure.
  virtual draw::LineMetrics Metrics(draw::FaceId id, std::uint16_t pixels) noexcept = 0;
  // Does a piece of work on a drop cap. Returns false on failure.
  virtual bool CapitalWork(CapitalJob&) noexcept { return false; }
  // Writes the advance and `rightMoved` of glyph 0 to `glyph`. The measure
  // counts a picture that is alone on a line as this glyph.
  virtual bool Placeholder(draw::FaceId id, std::uint16_t pixels, draw::Glyph& glyph) noexcept = 0;
  // Announces text that the caller will soon measure. The text can need more
  // glyphs than one face holds.
  virtual void Prefetch(draw::FaceId id, std::uint16_t pixels, std::string_view text,
                        draw::LetterForms forms) noexcept = 0;
  // Returns a face with the glyphs of `text`. The source can also write a
  // second face of the same size to `fallback` for characters that the first
  // lacks. If `fallback` is null, the first face must have all of them. Returns
  // an invalid face if the source cannot supply the whole text. Both faces are
  // valid until the next request.
  virtual draw::Face ForRun(draw::FaceId id, std::uint16_t pixels, std::string_view text, draw::LetterForms forms,
                            draw::Face* fallback) noexcept = 0;

 protected:
  ~RunFaceSource() = default;

 private:
  friend class FaceMeasure;
  BookShaper* shaper_ = nullptr;
  // The values of FaceMeasure::SetRunFace() for each style.
  std::array<std::uint32_t, FaceMeasure::kMostStyles> families_{};
  std::array<draw::FaceId, FaceMeasure::kMostStyles> ids_{};
  std::array<std::uint16_t, FaceMeasure::kMostStyles> pixels_{};
  // Caches the advance of each style's space. SetRunFace() clears its entry.
  std::array<std::optional<std::uint16_t>, FaceMeasure::kMostStyles> spaces_{};
  FaceMeasure scratch_;
};

// Walks a stretch of text in one style, glyph by glyph. At each position, it
// returns the first ligature in the face's list that matches the next
// characters, or else the glyph of the next character. FaceMeasure and the code
// that draws text both use it, so that they agree on the glyphs.
//
// The measure and the text must not change while the GlyphRun is in use.
class GlyphRun {
 public:
  GlyphRun(const FaceMeasure& measure, std::string_view text, std::uint16_t style) noexcept;

  // Returns the byte of the text at which the next glyph begins.
  std::size_t At() const noexcept { return at_; }
  // Writes the next glyph to `glyph`, and sets `drawn`. For a character that is
  // not drawn, it sets `drawn` to false and writes no glyph. Do not kern the
  // glyphs on either side of such a character. Returns false at the end of the
  // text.
  bool Next(draw::Glyph& glyph, bool& drawn) noexcept;

 private:
  // The most characters in a ligature.
  static constexpr std::size_t kMostJoined = 3;

  // Looks up characters until `wanted` are in glyphs_, or the text ends.
  void LookAhead(std::size_t wanted) noexcept;

  const FaceMeasure* measure_;
  std::string_view text_;
  std::uint16_t style_;
  std::uint64_t marks_;   // Bitmask of the glyphs that may begin a ligature.
  std::size_t at_ = 0;    // The byte at which the first character in glyphs_ begins.
  std::size_t read_ = 0;  // The byte at which the next character to look up begins.
  // The characters that LookAhead() has looked up and Next() has not returned:
  // the glyph of each, its length in bytes, and whether it is drawn.
  std::array<draw::Glyph, kMostJoined> glyphs_{};
  std::array<std::uint8_t, kMostJoined> bytes_{};
  std::array<bool, kMostJoined> drawn_{};
  std::size_t waiting_ = 0;
};

}  // namespace bn::layout
