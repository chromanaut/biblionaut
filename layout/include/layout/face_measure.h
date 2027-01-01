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

// Measures text in the faces of a fonts image (draw/font.h) for the paragraph
// setter, and supplies the glyphs that the text is then drawn with.
//
// The caller assigns each of the setter's style numbers a face, and may assign
// it a fallback face. A character is drawn with its style's face if the face
// has a glyph for it, otherwise with the style's fallback face if that face has
// one, and otherwise with the style's face's glyph for a missing character. The
// caller may set how far above its line's baseline a style's text is drawn, or
// below it (SetRise()). That changes nothing that the measure measures: raised
// text is laid out in a style of its own, so it is never kerned or joined with
// text that is not raised, or with text raised by another amount.
//
// A style may use small capitals (SetSmallCapitals()): each of its lowercase
// letters a to z is then drawn and measured as its face's small capital of that
// letter, where the face has one (draw::kFirstSmallCapital), and never as the
// fallback face's small capital. In a face that has small capitals of other
// letters, a letter without one is drawn as written, since a font leaves out
// the small capital of a letter that its small capitals do not change. In a
// face that has no small capitals at all, the letter is drawn as its capital,
// from the face or else the fallback, which is the nearest form there is: so a
// book that lowercases a name to set it in small capitals (CSS
// `text-transform`) shows the name in capitals, not in lowercase. Text in small
// capitals is laid out in a style of its own too, so a small capital is kerned
// only with what is beside it in that text, as its face kerns them, and is
// joined with nothing outside that text.
//
// A style may use old-style figures (SetOldstyleFigures()): each of its figures
// 0 to 9 is then drawn and measured as its face's old-style figure, where the
// face has one (draw::kFirstOldstyleFigure), and as written where it does not,
// as with small capitals.
//
// Some characters are never drawn and take no room, whatever glyph a face has
// for them: those that Unicode recommends displaying as nothing when there is
// no glyph for them (the property Default_Ignorable_Code_Point). A soft hyphen
// and a zero width space are two of them. So are the word joiner and U+FEFF
// that a book puts where no line may end, the selector after a symbol that
// selects which form of it is meant, and the marks that set the direction of
// text.
//
// Letters that a face joins are drawn as one glyph, a ligature: an f and an i
// as the face's fi. GlyphRun walks a stretch of text from its start, and
// at each position replaces the two or three glyphs there with the first of the
// face's ligatures that is made of them. A ligature is made of one face's
// glyphs, so a glyph that the fallback face supplied is never joined with a
// letter of the style's own face.
//
// Every glyph is drawn on a whole pixel, and the step from one glyph to the
// next is always the same number of pixels for the same two glyphs: the first's
// advance plus the face's kerning for the pair, both of which an image stores
// in quarters of a pixel, added and then rounded to the nearest pixel
// (PenStep()). So the same two letters are the same distance apart wherever
// they are on a page. Adding up the advances unrounded and rounding the pen's
// position would not achieve that: two letters would be a pixel further apart
// in one place than in another, depending on the fraction left over before
// them, and the difference is visible. Rounding the kerning by itself would not
// achieve it either: half a pixel of kerning would become a whole pixel or
// nothing.
//
// A style may have letter spacing (SetLetterSpacing()), which the book declares
// as `letter-spacing`: a whole number of pixels that the pen moves further
// after each character, or less far, the last one of a stretch, a space and a
// hyphen included. It is added after the rounding, so it keeps two letters the
// same distance apart everywhere too. Letters with letter spacing are never
// joined, because a ligature would leave no place to put it.
//
// `bn-font` moves a glyph's bitmap horizontally to align its stems with the
// pixels, by less than two pixels either way, and the image records how far it
// moved the glyph's two sides (draw/font.h). Before rounding, the pen step
// includes how much closer the moves of the first glyph's right side and the
// second glyph's left side brought the two glyphs. So the space between two
// letters is the font's, to the nearest pixel, as it would be if nothing had
// moved, and is not off by the sum of their moves. A stretch's last glyph has
// its right side's move included too; its first glyph is drawn at the pen
// position, with its left side offset from where the font places it by as much
// as `bn-font` moved it.
//
// Two glyphs are kerned, and letters are joined, when one follows the other in
// a stretch of text that the setter measures as one unit, which is as much of a
// word as is in one style. So nothing is kerned or joined across a space or
// across a change of style. Nothing is kerned or joined across a character that
// is not drawn either: after the glyph before that character, the pen moves by
// that glyph's own advance, as after the last glyph of a stretch. (The setter
// measures the text before a soft hyphen or a zero width space separately from
// the text after it. The other characters that are not drawn reach the measure
// inside their word.)
//
// A line's text is drawn as it would be with nothing before or after it. Where
// a line ends inside a word, at a place that the hyphenator found, the letters
// before that place are joined with one another and not with those after it,
// and the last of them is kerned with the hyphen and not with the letter that
// begins the next line; and the next line's letters are joined starting from
// its first letter. So "office" is an o, one glyph for its two f's and its i, a
// c and an e where it is whole; and an o, an f and a hyphen, then the glyph for
// fi, a c and an e, where a line ends between its f's. The widths that
// Measure() returns count each of these as it is drawn. The widths of the
// pieces from a cut onward add up to the width of the text from that cut onward
// laid out by itself. A piece's hyphen width is the amount by which a line that
// has the stretch from its start and ends there with a hyphen is wider than the
// sum of its pieces. Its line-end width is the amount by which such a line
// that ends there with nothing shown is wider than the sum of its pieces: there
// the last glyph before the cut moves the pen by its own step, not by its step
// kerned with the glyph after the cut. It is 0 where the line would be
// narrower, and only such a line is counted wider than it is drawn. A line
// that has only the middle of a stretch, beginning at one cut and ending at
// another, is also counted exactly, wherever it has a glyph that neither cut
// changes: one that is the same glyph of the same letters in the whole
// stretch, in the text from the first cut onward, and in the text up to the
// second cut.
//
// Where a cut falls between the letters of a ligature, the measure finds the
// glyphs after the cut afresh until they match those of the whole stretch,
// which, with ligatures of f, i and l, happens at once or one glyph later. The
// measure stops after kMostGlyphsApart glyphs, so that no text can make a call
// take long: in a word of nothing but f's, it then counts the text after such a
// cut with the ligature whole, which is wider than it is drawn and never
// narrower.
//
// Widths are in quarters of a pixel, as the setter counts, and each is a whole
// number of pixels: a space is rounded as a letter is. So what is drawn lines
// up exactly with what was measured, when the drawing code walks each
// stretch of a line with a GlyphRun and moves the pen by the same steps: after
// each glyph but the last of a stretch, the step it has before the next (the
// three-argument PenStep()); after the last, its own step; and where a hyphen
// is shown, the last glyph's step before the hyphen's glyph.
//
// The hyphen shown where a line ends inside a word is the style's U+2010,
// or its hyphen-minus if it has none.
//
// A style that stands for a picture among the words (PictureStyle(),
// layout/paragraph_setter.h) has no face and no rise. The measure counts its
// text as pictures as wide as the style states, which the caller makes a whole
// number of pixels, with no kerning on either side, no hyphen and nothing added
// at a line's end; and a space in it as a space in style 0.
//
// The measure finds a style's hyphen, and which of its glyphs begin a ligature,
// the first time it measures text in the style or a GlyphRun walks such
// text, and keeps them until the caller sets the style's face or its fallback.
// So the caller sets faces once they are held, and sets them again after they
// have been released and held again.

namespace bn::layout {

class GlyphRun;

class RunFaceSource;

class FaceMeasure final : public TextMeasure {
 public:
  // The most styles: as many as one word may be in.
  static constexpr std::size_t kMostStyles = ParagraphSetter::kMaxStyles;
  // The most glyphs that the measure examines after a cut inside a
  // ligature, in the text from the cut onward and in the whole stretch
  // together, to find where the two match again.
  static constexpr std::size_t kMostGlyphsApart = 8;

  // The source outlives this measure. A returned view lasts until the
  // next request. Keep the original styles and installed fallback intact.
  void UseRunFaces(RunFaceSource& source) noexcept { source_ = &source; }
  RunFaceSource* RunFaces() const noexcept { return source_; }
  void SetRunFace(std::uint16_t style, draw::FaceId id, std::uint16_t pixels, std::uint32_t family = 0) noexcept;
  BookShaper* Shaper() const noexcept;
  ShapedWord Shape(std::uint16_t style, std::string_view text, bool draw) const noexcept;
  std::uint16_t SpaceStep(std::uint16_t style) const noexcept;
  const FaceMeasure& ForText(std::uint16_t style, std::string_view text) const noexcept;

  // Sets the face that text in `style` is drawn in. A style with no face uses
  // style 0's face, and style 0's fallback with it.
  void SetFace(std::uint16_t style, draw::Face face) noexcept;
  // Sets the fallback face of every style; or of one style, for styles whose
  // faces have different sizes, each of which needs the fallback at its own
  // size.
  void SetFallback(draw::Face face) noexcept;
  void SetFallback(std::uint16_t style, draw::Face face) noexcept;
  draw::Face FaceOf(std::uint16_t style) const noexcept;
  draw::Face FallbackOf(std::uint16_t style) const noexcept;
  // How many pixels above its line's baseline text in `style` is drawn; a
  // negative number means below it. 0 until it is set; and a style with no face
  // uses style 0's, but one that stands for a picture has none.
  void SetRise(std::uint16_t style, std::int16_t pixels) noexcept;
  std::int16_t RiseOf(std::uint16_t style) const noexcept;
  // Whether text in `style` uses small capitals. False until it is set; it
  // belongs to the style itself, whatever face the style has.
  void SetSmallCapitals(std::uint16_t style, bool small) noexcept;
  bool SmallCapitalsOf(std::uint16_t style) const noexcept;
  // Whether text in `style` uses old-style figures, in the same way.
  void SetOldstyleFigures(std::uint16_t style, bool oldstyle) noexcept;
  bool OldstyleFiguresOf(std::uint16_t style) const noexcept;

  // How many pixels of space follow each character of text in `style`, besides
  // its own advance, in the same way; a negative number means that characters
  // stand that much closer together. 0 until it is set.
  void SetLetterSpacing(std::uint16_t style, std::int16_t pixels) noexcept;
  std::int16_t LetterSpacingOf(std::uint16_t style) const noexcept {
    return style < kMostStyles ? letterSpacings_[style] : std::int16_t{0};
  }

  // Writes to `glyph` the glyph that `codePoint` is drawn with in `style` when
  // it is joined with nothing. Returns false for a character that is not drawn,
  // or when there is no glyph to draw at all.
  bool GlyphFor(std::uint16_t style, std::uint32_t codePoint, draw::Glyph& glyph) const noexcept;
  // The glyph of the hyphen shown at a line's end.
  bool HyphenGlyph(std::uint16_t style, draw::Glyph& glyph) const noexcept;
  // Writes to `ligature` the glyph drawn in place of the first two or three of
  // `glyphs`, which are consecutive in `style`, and returns how many glyphs it
  // replaces: 0 if they are not joined.
  std::size_t Join(std::uint16_t style, std::span<const draw::Glyph> glyphs, draw::Glyph& ligature) const noexcept;
  // A bitmask of the glyphs that may begin a ligature in `style`, as
  // draw::Face::LigatureFirsts() returns it, for the style's face and its
  // fallback together: no ligature begins with a glyph whose bit is not set.
  // No bit is set for a style with letter spacing, whose letters are never
  // joined.
  std::uint64_t JoinMarks(std::uint16_t style) const noexcept {
    return LetterSpacingOf(style) != 0 ? 0 : KeptFor(style).firsts;
  }
  // Whether anything in `style` is ever joined.
  bool Joins(std::uint16_t style) const noexcept { return JoinMarks(style) != 0; }

  // The unit that widths are counted in: this many to a pixel.
  static constexpr std::uint16_t kUnitsToAPixel = 4;
  // The most pixels a width can hold.
  static constexpr std::uint16_t kMostPixels = 0xFFFF / kUnitsToAPixel;
  // The unit of the image's moves of a glyph's sides: this many to a pixel.
  static constexpr std::int32_t kMovesToAPixel = 64;
  // How many pixels the pen moves after `glyph` in a style with no letter
  // spacing: its advance, less how far its right side was moved back, rounded
  // to the nearest pixel, with halves rounded up, and never negative.
  static constexpr std::uint16_t PenStep(const draw::Glyph& glyph) noexcept {
    return Rounded((std::int32_t{glyph.advance} * (kMovesToAPixel / kUnitsToAPixel)) + glyph.rightMoved);
  }
  // How many pixels the pen moves after `glyph` in `style` where no glyph
  // follows it in its stretch: the step above plus the style's letter spacing,
  // and never negative. Code that draws what was measured moves the pen by
  // this and the step below, and by nothing else.
  std::uint16_t PenStep(std::uint16_t style, const draw::Glyph& glyph) const noexcept {
    return Spaced(PenStep(glyph), LetterSpacingOf(style));
  }
  // How many pixels the pen moves after `glyph` when `next` is drawn
  // immediately after it, both in `style`: the glyph's advance plus their
  // face's kerning for the pair, less how much closer the glyph's right side
  // and the next glyph's left side were moved, added in 64ths of a pixel and
  // then rounded to the nearest pixel, with halves rounded up, plus the
  // style's letter spacing, and never negative. Glyphs of two different faces
  // are not kerned, but their sides' moves still count. A glyph that a mark
  // with no advance of its own follows has no letter spacing after it: the mark
  // is drawn on that glyph, and the spacing comes after the mark. Nor has a
  // blank glyph that another follows, as in a run of no-break spaces, which is
  // one gap however many characters a book made it with: the spacing after the
  // gap's last glyph widens it once.
  std::uint16_t PenStep(std::uint16_t style, const draw::Glyph& glyph, const draw::Glyph& next) const noexcept;

  void Prefetch(std::string_view text, std::uint16_t style) noexcept override;
  using TextMeasure::Measure;
  void Measure(std::string_view text, std::uint16_t style, std::span<const std::uint8_t> ends,
               std::span<std::uint16_t> widths, std::span<std::uint16_t> hyphens,
               std::span<std::uint16_t> lineEnds) noexcept override;
  std::uint16_t SpaceWidth(std::uint16_t style) noexcept override;

  // Whether `codePoint` is drawn at all: every character is, except those with
  // Unicode's property Default_Ignorable_Code_Point.
  static bool Drawn(std::uint32_t codePoint) noexcept;

  // How many bytes it has been given to measure, over all its calls.
  std::uint64_t BytesMeasured() const noexcept { return bytesMeasured_; }

 private:
  // Rounds 64ths of a pixel to the nearest whole pixel, with halves rounded up,
  // and never returns less than 0.
  static constexpr std::uint16_t Rounded(std::int32_t sixtyFourths) noexcept {
    return static_cast<std::uint16_t>((std::max<std::int32_t>(sixtyFourths, 0) + (kMovesToAPixel / 2)) /
                                      kMovesToAPixel);
  }
  // Whether a glyph is drawn as nothing, as a space is.
  static constexpr bool Blank(const draw::Glyph& glyph) noexcept { return glyph.width == 0 || glyph.height == 0; }
  // A step of the pen with `spacing` pixels added to it, and never less than 0.
  static constexpr std::uint16_t Spaced(std::uint16_t step, std::int16_t spacing) noexcept {
    return static_cast<std::uint16_t>(std::max<std::int32_t>(std::int32_t{step} + spacing, 0));
  }

  // A pen's position along some glyphs: the pixels before the last of them,
  // whose step is not known until the glyph that follows it is known.
  struct Pen {
    std::uint32_t pixels = 0;
    draw::Glyph last;
    bool has = false;  // There is a last glyph, with nothing yet after it.
  };

  // Moves the pen past its last glyph, which `glyph` follows.
  void Put(Pen& pen, std::uint16_t style, const draw::Glyph& glyph) const noexcept;
  // Moves the pen past its last glyph, which nothing drawn follows.
  void PutNothing(Pen& pen, std::uint16_t style) const noexcept;
  // The pen's position after its last glyph if `next` follows that glyph;
  // `next` is null when nothing follows.
  std::uint32_t PenAfter(const Pen& pen, std::uint16_t style, const draw::Glyph* next) const noexcept;
  // The total width of the pieces of `text` before byte `cut`, where the cut
  // falls between the letters of a ligature: the amount by which the whole text
  // is wider than the text from the cut onward. `whole` is the pen through the
  // whole text's glyphs up to that ligature, and `rest` walks the glyphs after
  // it.
  std::uint32_t BeforeCut(Pen whole, GlyphRun rest, std::string_view text, std::size_t cut,
                          std::uint16_t style) const noexcept;

  // What the measure finds for a style the first time it needs it, and keeps
  // until a face is set: the glyph of the style's hyphen, if it has one, and
  // the bitmask of the glyphs that may begin a ligature.
  struct Kept {
    bool known = false;
    bool hasHyphen = false;
    draw::Glyph hyphen;
    std::uint64_t firsts = 0;
  };
  const Kept& KeptFor(std::uint16_t style) const noexcept;
  // The style whose face, fallback and kept values `style` uses: `style`
  // itself, or style 0 if `style` has no face.
  std::size_t Own(std::uint16_t style) const noexcept;
  // Whether the face of the style numbered `own` has a small capital of any
  // letter, which the measure finds the first time it needs to know, in at
  // most 26 searches, and keeps until that style's face is set.
  bool HasSmallCapitals(std::size_t own) const noexcept;
  enum class Known : std::uint8_t { kUnknown, kNo, kYes };

  draw::LetterForms Forms(std::uint16_t style) const noexcept {
    return {.smallCapitals = SmallCapitalsOf(style), .oldstyleFigures = OldstyleFiguresOf(style)};
  }
  RunFaceSource* source_ = nullptr;
  void MeasureStretch(std::string_view stretch, std::uint16_t style, std::span<const std::uint8_t> ends,
                      std::span<std::uint16_t> widths, std::span<std::uint16_t> hyphens,
                      std::span<std::uint16_t> lineEnds) const noexcept;
  std::array<draw::Face, kMostStyles> faces_{};
  std::array<draw::Face, kMostStyles> fallbacks_{};
  std::array<std::int16_t, kMostStyles> rises_{};
  std::array<std::int16_t, kMostStyles> letterSpacings_{};
  // Each style's small capital and old-style figure flags.
  static constexpr std::uint8_t kSmallCapitals = 1;
  static constexpr std::uint8_t kOldstyleFigures = 2;
  void SetForm(std::uint16_t style, std::uint8_t form, bool on) noexcept;
  bool HasForm(std::uint16_t style, std::uint8_t form) const noexcept;
  std::array<std::uint8_t, kMostStyles> forms_{};
  mutable std::array<Kept, kMostStyles> kept_{};
  mutable std::array<Known, kMostStyles> smallCapitals_{};
  std::uint64_t bytesMeasured_ = 0;
};

// Supply a primary face and optional same-size fallback for a whole stretch.
// The source owns a temporary measure so rendering never consumes an
// additional style slot. Only a reader that opts in pays for it.
class RunFaceSource {
 public:
  void UseShaper(BookShaper& shaper) noexcept { shaper_ = &shaper; }
  virtual BodyRange BodySizes(draw::FamilyId family) const noexcept = 0;
  // The identity includes every file and policy that can affect layout.
  // A temporary failure makes the current count unsafe to persist.
  virtual std::uint32_t LayoutChecksum(std::uint32_t image) const noexcept = 0;
  virtual std::uint32_t Unavailable() const noexcept = 0;
  // File-backed reading may have no corresponding installed text faces.
  virtual BodyRange RunSizes() const noexcept = 0;
  virtual draw::FaceId Resolve(draw::FaceId id) const noexcept = 0;
  virtual draw::LineMetrics Metrics(draw::FaceId id, std::uint16_t pixels) noexcept = 0;
  virtual bool CapitalWork(CapitalJob&) noexcept { return false; }
  // A picture alone on a line takes glyph zero's advance and right move.
  virtual bool Placeholder(draw::FaceId id, std::uint16_t pixels, draw::Glyph& glyph) noexcept = 0;
  // A preview can cover more glyphs than one face can hold.
  virtual void Prefetch(draw::FaceId id, std::uint16_t pixels, std::string_view text,
                        draw::LetterForms forms) noexcept = 0;
  // Both faces must remain usable until the next request. Without
  // fallback storage the primary face alone must cover the stretch.
  virtual draw::Face ForRun(draw::FaceId id, std::uint16_t pixels, std::string_view text, draw::LetterForms forms,
                            draw::Face* fallback) noexcept = 0;

 protected:
  ~RunFaceSource() = default;

 private:
  friend class FaceMeasure;
  BookShaper* shaper_ = nullptr;
  std::array<std::uint32_t, FaceMeasure::kMostStyles> families_{};
  std::array<draw::FaceId, FaceMeasure::kMostStyles> ids_{};
  std::array<std::uint16_t, FaceMeasure::kMostStyles> pixels_{};
  // Caches the advance of each style's space. SetRunFace() clears its entry.
  std::array<std::optional<std::uint16_t>, FaceMeasure::kMostStyles> spaces_{};
  FaceMeasure scratch_;
};

// Walks a stretch of text in one style one glyph at a time, as the
// measure measures the text and as it is to be drawn: a ligature where the face
// joins the two or three characters at that position, and otherwise the
// character's own glyph.
//
// The measure and the text must not change while it is in use.
class GlyphRun {
 public:
  GlyphRun(const FaceMeasure& measure, std::string_view text, std::uint16_t style) noexcept;

  // How many bytes of the text the glyphs returned so far cover: where the next
  // glyph begins.
  std::size_t At() const noexcept { return at_; }
  // Writes the next glyph to `glyph`. Sets `drawn` to false for a character
  // that is not drawn, which has no glyph; nothing is joined or kerned across
  // such a character. Returns false at the end of the text.
  bool Next(draw::Glyph& glyph, bool& drawn) noexcept;

 private:
  // The most characters a face joins.
  static constexpr std::size_t kMostJoined = 3;

  // Looks up characters until `wanted` are waiting, or the text ends.
  void LookAhead(std::size_t wanted) noexcept;

  const FaceMeasure* measure_;
  std::string_view text_;
  std::uint16_t style_;
  std::uint64_t marks_;   // Bitmask of the glyphs that may begin a ligature.
  std::size_t at_ = 0;    // Where the first waiting character begins.
  std::size_t read_ = 0;  // Where the first character not yet looked up begins.
  // The characters looked up and not yet returned: each one's glyph, how many
  // bytes it has, and whether it is drawn.
  std::array<draw::Glyph, kMostJoined> glyphs_{};
  std::array<std::uint8_t, kMostJoined> bytes_{};
  std::array<bool, kMostJoined> drawn_{};
  std::size_t waiting_ = 0;
};

}  // namespace bn::layout
