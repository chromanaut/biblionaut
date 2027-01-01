#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "draw/font.h"
#include "layout/face_measure.h"
#include "layout/paragraph_setter.h"

namespace bn::layout {

// Receives the glyphs of a line, its inline pictures, and the movements of the
// pen. These functions must not call the placer.
class GlyphSink {
 public:
  // Receives a glyph to draw. Its bitmap begins Glyph::left pixels after `pen`,
  // and the bitmap's top is `rise` plus Glyph::top pixels above the line's
  // baseline. For a combining mark, `pen` and `rise` include the move onto its
  // letter, and for a shaped word, they include the shaper's offsets. So `pen`
  // can be before the previous glyph's pen position.
  virtual void OnGlyph(const draw::Glyph& glyph, std::int32_t pen, std::int32_t rise) noexcept = 0;
  // A movement of the pen from `from` to `to`, over text that the caller passed
  // in `style` with `marks`. The text is `rise` pixels above the line's
  // baseline. A movement over a space includes the space's share of the
  // justification.
  struct Step {
    std::int32_t from = 0;
    std::int32_t to = 0;
    std::int16_t rise = 0;
    std::uint16_t style = 0;
    std::uint8_t marks = 0;
    bool space = false;  // Whether the movement is over white space, and not over a glyph or a picture.
  };
  // Receives each movement of the pen, from the line's start to its end. Each
  // starts where the previous one ended. The movement over a glyph or a picture
  // comes after the glyph or the picture.
  virtual void OnStep(const Step& step) noexcept = 0;
  // Receives an inline picture, which is `width` pixels wide and has its left
  // edge at `pen`.
  virtual void OnPicture(std::int32_t pen, std::uint16_t width) noexcept = 0;

 protected:
  ~GlyphSink() = default;  // Never destroyed through the interface.
};

// Computes the positions of the glyphs on a line that ParagraphSetter laid out.
// docs/line-placer.md explains the rules.
//
// For each line, call Begin(), then OrderLine() for a line of a book, then
// Add() for the line's text in order, and then End(). Pass the text in the
// styles in which the setter laid it out. The text can be cut anywhere, even
// inside a character, and has to stay valid only until Add() returns.
//
// All positions are whole pixels. Without justification, the line is usually as
// wide as the setter computed (TextLine::width). It can differ in these cases:
//   - A line that ends inside a word without a hyphen can be a little narrower.
//   - A word that is longer than kMostStretchBytes, or wider than a line, can
//     be a few pixels narrower or wider.
//   - A line that begins inside a shaped word can be narrower or wider, because
//     the measure does not shape the rest of the word by itself.
//
// Used by one task.
class LinePlacer {
 public:
  // The most bytes that the placer kerns and joins as one stretch, the part of
  // a word that is in one style. It divides a longer stretch into parts of this
  // many bytes, plus the rest of a character that begins before the limit.
  static constexpr std::size_t kMostStretchBytes = ParagraphSetter::kMaxWordBytes;
  // The bits of Add()'s `marks` that the placer keeps.
  static constexpr std::uint8_t kMarks = 3;

  // `measure` must be the measure with which the setter laid out the line, with
  // the same faces set and held. It must outlive this object.
  explicit LinePlacer(const FaceMeasure& measure) noexcept : measure_(&measure) {}

  // Begins a line at the pen position `pen`. To justify the line, the placer
  // distributes `spread` pixels among its `spaces` gaps between words
  // (TextLine::spaces). If `spaces` is 0, it ignores `spread`. `sink` must
  // outlast the call to End().
  void Begin(GlyphSink& sink, std::int32_t pen, std::uint32_t spread, std::uint16_t spaces) noexcept;
  // Call this after Begin() to place the line's words in visual order, which
  // differs from the order of the text in a line with Hebrew or Arabic. It has
  // no effect if the measure has no BookShaper with fonts. Otherwise, the
  // placer collects the text, and may report no glyphs before End().
  //
  // `rightToLeft` is true for a block that is read from right to left.
  // If it is false, the line's first letter with a direction decides. The words
  // stay in logical order if the line has a picture, if End() adds a hyphen, or
  // if the line has more text than the shaper can hold.
  //
  // The shaper holds one line at a time. Until End(), other placers can use the
  // same measure, but must not call this.
  void OrderLine(bool rightToLeft) noexcept;
  // Adds the next part of the line's text, in the style `style`. A style from
  // PictureStyle() makes each character an inline picture. `marks` is two flags
  // with a meaning that the caller chooses, such as underlined text, which the
  // placer returns in GlyphSink::Step. They are not combining marks.
  void Add(std::string_view text, std::uint16_t style, std::uint8_t marks = 0) noexcept;
  // Ends the line, and adds a hyphen if `hyphen` is true (TextLine::hyphen).
  // Returns the pen position after the last glyph and the hyphen.
  std::int32_t End(bool hyphen) noexcept;

  // Returns the pen position after the glyphs reported so far. It does not
  // include text that the placer still collects.
  std::int32_t Pen() const noexcept { return pen_; }

 private:
  // The size of a stretch, plus the rest of a character that began before
  // kMostStretchBytes.
  static constexpr std::size_t kStretchBufferBytes = kMostStretchBytes + 3;

  // Reports the glyphs of the stretch collected so far. If `more` is false, and
  // the shaper did not shape the stretch, it leaves the last glyph in kept_, so
  // that End() can kern it with a hyphen. Returns the measure that End() uses
  // for the kept glyph and the hyphen.
  const FaceMeasure& Flush(bool more) noexcept;
  // Stores the kept glyph's position in letter_, for the combining mark that
  // follows it. `characters` is the kept glyph's text, which has several
  // characters if the glyph is a ligature. If the kept glyph is also a mark,
  // letter_ already describes the letter of both marks.
  void FindLetter(std::string_view characters) noexcept;
  // Computes across_ and up_ for `mark`, the glyph of `character`, and adds the
  // mark's rows to letter_. Without a letter, or for a combining class that the
  // placer does not move, both are 0 and letter_ does not change.
  void PutOnLetter(const FaceMeasure& measure, const draw::Glyph& mark, std::uint32_t character) noexcept;
  // Reports the kept glyph, if there is one, and moves the pen past it. Kerns
  // the glyph with `next` if `next` is not null.
  void PlaceKept(const FaceMeasure& measure, const draw::Glyph* next) noexcept;
  // Moves the pen by `by` pixels, and reports the movement.
  void Move(std::int32_t by, std::uint16_t style, std::uint8_t marks, bool space) noexcept;
  // Return and set the caller's marks of byte `at` of the stretch.
  std::uint8_t MarksAt(std::size_t at) const noexcept;
  void SetMarks(std::size_t at, std::uint8_t marks) noexcept;

  const FaceMeasure* measure_;
  // Places the text that OrderLine() collected, in visual order if `reorder` is
  // true, and stops collecting.
  void Replay(bool reorder) noexcept;
  // Places text in the order in which it arrives.
  void PlaceText(std::string_view text, std::uint16_t style, std::uint8_t marks) noexcept;
  BookShaper* ordering_ = nullptr;  // The shaper that collects the line, or null.
  GlyphSink* sink_ = nullptr;
  std::int32_t pen_ = 0;
  // The justification. Each of the `spaces_` gaps between words receives
  // `extra_` pixels, and `leftOver_` of the gaps receive one more. `owed_` is
  // the part of such a pixel that is due so far, in units of 1/`spaces_` pixel.
  std::int32_t extra_ = 0;
  std::int32_t leftOver_ = 0;
  std::int32_t spaces_ = 0;
  std::int32_t owed_ = 0;
  bool inSpace_ = false;
  // The stretch that the placer collects, the caller's marks of its bytes (two
  // bits for each), and its style.
  std::array<char, kStretchBufferBytes> stretch_{};
  std::array<std::uint8_t, (kStretchBufferBytes + 3) / 4> marks_{};
  std::size_t stretchSize_ = 0;
  std::uint16_t style_ = 0;
  // The last glyph read, with its style and the caller's marks. The placer
  // reports it once the next glyph is known, because the two may be kerned.
  draw::Glyph kept_;
  bool keeping_ = false;
  std::uint16_t keptStyle_ = 0;
  std::uint8_t keptMarks_ = 0;
  std::uint8_t lastMarks_ = 0;  // The caller's marks of the last byte of text, for a hyphen.
  // The letter for the next combining mark, in pixels. `middle` and `middleRow`
  // are twice the column and the row of its middle, which can be between two
  // pixels. `top` and `bottom` include the marks already on the letter. Rows
  // count up from the baseline of the letter's style.
  struct Letter {
    std::int32_t middle = 0;
    std::int32_t middleRow = 0;
    std::int32_t top = 0;
    std::int32_t bottom = 0;
  };
  Letter letter_;
  bool hasLetter_ = false;
  // The distance from the pen to the kept glyph, to the right and up, if the
  // glyph is a combining mark.
  std::int32_t across_ = 0;
  std::int32_t up_ = 0;
  // Whether the last text was a picture, or a continuation byte that has no
  // width because of a picture. A line that ends there shows no hyphen.
  bool afterPicture_ = false;
};

}  // namespace bn::layout
