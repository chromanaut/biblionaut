#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "draw/font.h"
#include "layout/face_measure.h"
#include "layout/paragraph_setter.h"

// Where the glyphs of a line of laid-out text go.
//
// The paragraph setter reports which part of a paragraph's text is on a
// line and how wide the measure found it (layout/paragraph_setter.h,
// TextLine). The code that draws the line passes its text here again, in the
// styles that the setter laid it out in, and the placer reports each glyph
// that is drawn and the pen position for it. Everything is in whole pixels,
// as the measure counted the line (layout/face_measure.h).
//
// The placer reads the text one stretch at a time: the text between two
// spaces in one style, which the measure was given as one unit. It draws a
// stretch in the glyphs that the measure counted it in, with its letters
// joined where its face joins them (GlyphRun). It draws each glyph at the
// pen position, and the pen moves on by the step that the measure gave the
// glyph, kerned with the next glyph in the stretch. So two letters are the
// same distance apart here as anywhere else, and a line of words ends where
// the setter computed that it would. Nothing is kerned across a space, a change
// of style or a character that is not drawn. The step includes the style's
// letter spacing (FaceMeasure::SetLetterSpacing()), as the width of a space and
// the step of a hyphen do.
//
// A space, a tab or a carriage return moves the pen by the width of a space
// in its style, and a run of them is one place between words, as the setter
// counts it. The extra width that justifies a line goes to those places.
// Each place receives the same amount, and as many places as there are
// pixels still left over receive one more pixel each, spread evenly along
// the line.
//
// A line that ends inside a word where a hyphen is shown has the hyphen
// after its last glyph, kerned with that glyph and in its style.
//
// Text in a style that stands for a picture among the words (PictureStyle(),
// layout/paragraph_setter.h) is pictures, as the measure counts it: each byte
// that does not continue a character is a picture as wide as the style states,
// and a byte that continues one has no width. The placer reports each picture
// at once (GlyphSink::OnPicture()), with the pen where its left edge goes, and
// moves the pen past it. Nothing before a picture is kerned with it, and a
// line that ends with a picture shows no hyphen. A byte that continues a
// character straight after a picture has no width, whatever style it comes
// in, as in the setter, which puts such a byte in the style of the byte
// before it; so has such a byte in a picture's style that continues nothing,
// and a line that ends with one shows no hyphen either.
//
// A combining mark that the importer could not compose with its letter is a
// glyph of its own, with no advance. A font draws most of its marks around the
// pen or a little before it, and states elsewhere where each goes on each
// letter, which a fonts image does not hold. So the placer puts a mark on the
// glyph before it in the stretch, its letter, by where the two pictures' columns
// and rows are:
//
//   - a mark above, below or through its letter is centered on the letter's
//     columns: on the last letter's share of them where a ligature is before
//     the mark, and on the advance of a letter with no picture, such as a
//     no-break space. In an italic face, the center moves with the slant of the
//     strokes, right for a mark above and left for one below;
//   - a mark above whose picture touches the letter's rows, or reaches into
//     them, moves up, to stand as far above the letter as the font has it above
//     an x. Such a mark below moves down by as much as the letter reaches below
//     the baseline. So a second mark on the same side goes past the first;
//   - a mark that joins its letter to the next one, such as a tie, stays at the
//     pen, which is between the two, and only moves up or down.
//
// Unicode's canonical combining class states which of these a mark is. The
// placer draws at the pen, where the font has it, a mark with nothing before it
// in its stretch (at a line's start, or after a space, a picture or a change of
// style), a mark that belongs at a letter's right, and every other glyph with
// no advance. A mark in a face that gives it an advance is a glyph like any
// other. A mark's place moves no other glyph: the pen goes on from the letter
// as if the mark were not moved.
//
// The placer reports each glyph with how far above the line's baseline the
// text of its style is drawn (FaceMeasure::RiseOf()). The pen advances for a
// raised or lowered glyph as for any other glyph, so raising or lowering
// text moves nothing along the line.
//
// The caller may pass text with two marks that it defines. The placer keeps the
// marks with each byte and reports them with every pen movement
// (GlyphSink::OnStep()): over a glyph, by the glyph's step; over a space, by
// the space's width plus that place's share of the justification; and over
// the hyphen. A glyph has the marks of the first byte it stands for, and the
// hyphen has those of the last byte of text before it. So the code that
// draws a line under or through some of the text knows how far that text
// extends, including its spaces and its kerning, and whether a movement was
// over a space. Each movement reported from a line's start to its end starts
// where the one before ended, as the pen goes.
//
// A stretch longer than kMostStretchBytes is drawn in parts of that many
// bytes, with a character in progress finished first, and nothing is kerned
// from one part to the next. The setter also splits such a long word into
// parts, and measures a word wider than a line one character at a time,
// with no kerning. So such a word may be drawn a few pixels narrower or
// wider than the setter counted it.
//
// The text arrives in pieces, in order, and a stretch may span several
// pieces. The placer keeps a piece's bytes only until the call that passed
// them returns. A call reads the bytes it is passed once, and looks up a glyph
// for each of their characters at most once more. Used by one task.

namespace bn::layout {

// Receives a line's glyphs and the pen's movements.
class GlyphSink {
 public:
  // A glyph that is drawn, the pen position for it, and how many pixels
  // above the line's baseline it stands: its picture starts Glyph::left
  // pixels after the pen, and its top is Glyph::top pixels above where it
  // stands. For a combining mark that the placer puts on its letter, `pen` and
  // `rise` are those that draw it there, and so `pen` may be before the pen of
  // the glyph before it. It must not call the placer.
  virtual void OnGlyph(const draw::Glyph& glyph, std::int32_t pen, std::int32_t rise) noexcept = 0;
  // The pen moved over text: from `from` to `to`, over text passed in
  // `style` with `marks`, which stands `rise` pixels above the baseline. The
  // placer reports a glyph's movement after the glyph. It must not call the
  // placer.
  struct Step {
    std::int32_t from = 0;
    std::int32_t to = 0;
    std::int16_t rise = 0;
    std::uint16_t style = 0;
    std::uint8_t marks = 0;
    bool space = false;  // Over a space, a tab or what ends a line, and not a glyph.
  };
  virtual void OnStep(const Step& step) noexcept = 0;
  // A picture among the words, `width` pixels wide, whose left edge goes at
  // `pen`. The placer reports the pen's movement over it afterward. It must
  // not call the placer. A sink that draws no pictures ignores it.
  virtual void OnPicture(std::int32_t pen, std::uint16_t width) noexcept = 0;

 protected:
  ~GlyphSink() = default;  // Never destroyed through the interface.
};

class LinePlacer {
 public:
  // The most bytes of a stretch that the placer draws as one: as many as
  // the setter accepts as one word.
  static constexpr std::size_t kMostStretchBytes = ParagraphSetter::kMaxWordBytes;
  // The marks that the caller may pass with text (GlyphSink::Step): two bits.
  static constexpr std::uint8_t kMarks = 3;

  // `measure` is the measure that the line was laid out with, holding the
  // faces it had then. It must outlive this object.
  explicit LinePlacer(const FaceMeasure& measure) noexcept : measure_(&measure) {}

  // Begins a line whose pen starts at `pen`. The placer shares `spread`
  // pixels out among the line's `spaces` places between words; with no
  // places, the pixels go nowhere. The placer reports the glyphs to `sink`,
  // which stays alive until End().
  void Begin(GlyphSink& sink, std::int32_t pen, std::uint32_t spread, std::uint16_t spaces) noexcept;
  // Only the book drawer opts in. Other placers can use the same
  // measure while the drawer holds a partially collected line.
  void OrderLine(bool rightToLeft) noexcept;
  // Adds more of the line's text, in the style `style`, with `marks` (of
  // which the placer keeps only the bits in kMarks).
  void Add(std::string_view text, std::uint16_t style, std::uint8_t marks = 0) noexcept;
  // Ends the line. `hyphen` is true if a hyphen is shown after it. Returns
  // the pen position at the end: after the last glyph and the hyphen.
  std::int32_t End(bool hyphen) noexcept;

  // The current pen position, not counting the stretch still being collected.
  std::int32_t Pen() const noexcept { return pen_; }

 private:
  // Room for a stretch, plus the rest of the character that was in progress
  // when the stretch reached kMostStretchBytes.
  static constexpr std::size_t kStretchBufferBytes = kMostStretchBytes + 3;

  // Draws the stretch collected so far. `more` is true if more of the line's
  // text follows it, so that the placer does not keep its last glyph for a
  // hyphen.
  const FaceMeasure& Flush(bool more) noexcept;
  // Records in letter_ where the kept glyph's picture is, for a mark that
  // follows it in the stretch. `characters` is the text that the kept glyph
  // stands for. After another mark, letter_ already describes the letter of
  // both.
  void FindLetter(std::string_view characters) noexcept;
  // Computes how far from the pen `mark`, the glyph of `character`, goes to be
  // on letter_, and adds its rows to letter_'s.
  void PutOnLetter(const FaceMeasure& measure, const draw::Glyph& mark, std::uint32_t character) noexcept;
  // Reports the kept glyph to the sink and moves the pen past it: by its
  // step before `next`, if `next` follows it, and by its own step otherwise.
  void PlaceKept(const FaceMeasure& measure, const draw::Glyph* next) noexcept;
  // Moves the pen `by`, over text in `style` with `marks`, and reports the
  // movement to the sink.
  void Move(std::int32_t by, std::uint16_t style, std::uint8_t marks, bool space) noexcept;
  // Read and set the marks of byte `at` of the stretch.
  std::uint8_t MarksAt(std::size_t at) const noexcept;
  void SetMarks(std::size_t at, std::uint8_t marks) noexcept;

  const FaceMeasure* measure_;
  void Replay(bool reorder) noexcept;
  void PlaceText(std::string_view text, std::uint16_t style, std::uint8_t marks) noexcept;
  BookShaper* ordering_ = nullptr;
  GlyphSink* sink_ = nullptr;
  std::int32_t pen_ = 0;
  // The justification: the pixels each place receives, how many places
  // receive one more, and how much of those is owed so far, in units of
  // 1/`spaces_` of a pixel.
  std::int32_t extra_ = 0;
  std::int32_t leftOver_ = 0;
  std::int32_t spaces_ = 0;
  std::int32_t owed_ = 0;
  bool inSpace_ = false;
  // The stretch being collected and its style, and the marks of its bytes,
  // two bits each, four per byte.
  std::array<char, kStretchBufferBytes> stretch_{};
  std::array<std::uint8_t, (kStretchBufferBytes + 3) / 4> marks_{};
  std::size_t stretchSize_ = 0;
  std::uint16_t style_ = 0;
  // The last glyph read, which the placer reports once it knows what
  // follows it, with its style and its marks.
  draw::Glyph kept_;
  bool keeping_ = false;
  std::uint16_t keptStyle_ = 0;
  std::uint8_t keptMarks_ = 0;
  std::uint8_t lastMarks_ = 0;  // The marks of the last byte of text, which a hyphen receives.
  // The letter that a combining mark goes on, in pixels: twice the column of its
  // middle and twice the row of its middle, both of which may lie between two
  // pixels; and the rows between which it and the marks already on it are. Rows
  // count up from where the text of the style stands.
  struct Letter {
    std::int32_t middle = 0;
    std::int32_t middleRow = 0;
    std::int32_t top = 0;
    std::int32_t bottom = 0;
  };
  Letter letter_;
  bool hasLetter_ = false;
  // How far from the pen the kept glyph is drawn, if it has no advance.
  std::int32_t across_ = 0;
  std::int32_t up_ = 0;
  // The last byte of text was a picture's, or a byte of no width in a
  // picture's style or after a picture.
  bool afterPicture_ = false;
};

}  // namespace bn::layout
