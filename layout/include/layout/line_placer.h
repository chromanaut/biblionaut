#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "draw/font.h"
#include "layout/face_measure.h"
#include "layout/paragraph_setter.h"

// Where the glyphs of a line of set text go.
//
// The paragraph setter says which of a paragraph's text is on a line and how
// wide the measure found it (layout/paragraph_setter.h, TextLine). Whoever
// draws the line gives its text here again, in the styles it was set in, and
// is told each glyph that is drawn and where the pen is for it. Everything
// is in whole pixels, as the measure counted the line
// (layout/face_measure.h).
//
// The text is gone through a stretch at a time: what lies between two
// spaces in one style, which is what the measure was given as one. A
// stretch is drawn in the glyphs the measure counted it in, its letters
// joined where its face joins them (GlyphRun); a glyph is drawn where the
// pen is, and the pen moves on by the step the measure gave the glyph,
// kerned with the glyph after it in the stretch. So two letters are as far
// apart here as anywhere else, and a line of words ends where the setter
// was told it would. Nothing is kerned across a space, a change of style or
// a character that is not drawn.
//
// A space, a tab or a carriage return moves the pen by the width of a space
// in its style, and a run of them is one place between words, as the setter
// has it. What a line is to be spread by goes to those places: the same to
// each, and a pixel more to as many of them as there are pixels still left
// over, taken evenly along the line.
//
// A line that ends inside a word where a hyphen is shown has the hyphen
// after its last glyph, which is kerned with it, and is in its style.
//
// Each glyph is told with how far above the line's baseline its style's
// text is drawn (FaceMeasure::RiseOf()), and the line's pen is the same
// for it as for any other: text raised or lowered moves nothing along the
// line.
//
// Text may be given with two marks of the caller's own, which the placer
// keeps with each of its bytes and tells back with every move of the pen
// (GlyphSink::OnStep()): over a glyph, as far as its step; over a space, by
// its width and the share of the spread its place has; and over the
// hyphen. A glyph has the marks of the first byte it stands for, and the
// hyphen those of the last byte of text before it. So whoever
// draws a line under or through some of its text knows how far that text
// goes, its spaces and its kerning among it, and whether a move was over a
// space; and the moves told from a line's start to its end follow on from
// one another, as the pen goes.
//
// A stretch longer than kMostStretchBytes is drawn in parts of that many
// bytes, a character under way being finished first, and nothing is kerned
// from one part to the next. The setter takes so long a word in parts too,
// and one wider than a line a character at a time, where it kerns nothing:
// so such a word may be drawn a few pixels narrower or wider than it was
// counted.
//
// The text is given in pieces, in order, and a stretch may lie across
// pieces: a piece's bytes are kept only until the call that gave them
// returns. A call goes through the bytes it is given once, and looks up a
// glyph for each character of them at the most once more. Used by one task.

namespace bn::layout {

// What is told of a line's glyphs.
class GlyphSink {
 public:
  // A glyph that is drawn, where the pen is for it, and how many pixels
  // above the line's baseline it stands: its picture goes Glyph::left
  // pixels on from the pen, and its top Glyph::top pixels above where it
  // stands. It must not call the placer.
  virtual void OnGlyph(const draw::Glyph& glyph, std::int32_t pen, std::int32_t rise) noexcept = 0;
  // The pen moved over text: from `from` to `to`, over what was given in
  // `style` with `marks`, which stands `rise` pixels above the baseline; a
  // glyph's move is told after the glyph. It must not call the placer.
  struct Step {
    std::int32_t from = 0;
    std::int32_t to = 0;
    std::int16_t rise = 0;
    std::uint16_t style = 0;
    std::uint8_t marks = 0;
    bool space = false;  // Over a space, a tab or what ends a line, and not a glyph.
  };
  virtual void OnStep(const Step& step) noexcept = 0;

 protected:
  ~GlyphSink() = default;  // Never destroyed through the interface.
};

class LinePlacer {
 public:
  // The most bytes of a stretch that are drawn as one: as many as the
  // setter takes as one word.
  static constexpr std::size_t kMostStretchBytes = ParagraphSetter::kMaxWordBytes;
  // The marks text may be given with (GlyphSink::Step): two bits.
  static constexpr std::uint8_t kMarks = 3;

  // `measure` is what the line was set with, and has the faces it had then.
  // It outlasts this.
  explicit LinePlacer(const FaceMeasure& measure) noexcept : measure_(&measure) {}

  // Begins a line whose pen starts at `pen`. `spread` pixels are shared out
  // among the line's `spaces` places between words; with no places they go
  // nowhere. `sink` is told the glyphs, and stays alive until End().
  void Begin(GlyphSink& sink, std::int32_t pen, std::uint32_t spread, std::uint16_t spaces) noexcept;
  // More of the line's text, in the style `style`, with `marks` (of which
  // only kMarks are kept).
  void Add(std::string_view text, std::uint16_t style, std::uint8_t marks = 0) noexcept;
  // The line is over; `hyphen` if a hyphen is shown after it. Returns where
  // the pen is left: after the last glyph, and the hyphen.
  std::int32_t End(bool hyphen) noexcept;

  // Where the pen is now, but for the stretch still being gathered.
  std::int32_t Pen() const noexcept { return pen_; }

 private:
  // Room for a stretch, and for the character that was under way when one
  // came to kMostStretchBytes.
  static constexpr std::size_t kStretchBufferBytes = kMostStretchBytes + 3;

  // Draws the stretch gathered so far. `more` if text of the line follows
  // it, so that its last glyph is not kept for a hyphen.
  void Flush(bool more) noexcept;
  // Tells the sink of the glyph that is kept, and moves the pen past it: by
  // its step before `next`, if `next` follows it, and by its own otherwise.
  void PlaceKept(const draw::Glyph* next) noexcept;
  // Moves the pen `by`, over text in `style` with `marks`, and tells the
  // sink.
  void Move(std::int32_t by, std::uint16_t style, std::uint8_t marks, bool space) noexcept;
  // The marks of byte `at` of the stretch, and setting them.
  std::uint8_t MarksAt(std::size_t at) const noexcept;
  void SetMarks(std::size_t at, std::uint8_t marks) noexcept;

  const FaceMeasure* measure_;
  GlyphSink* sink_ = nullptr;
  std::int32_t pen_ = 0;
  // What is spread: the pixels each place has, how many places have one
  // more, and of those how much is owed so far, in parts of a pixel,
  // `spaces_` to one.
  std::int32_t extra_ = 0;
  std::int32_t leftOver_ = 0;
  std::int32_t spaces_ = 0;
  std::int32_t owed_ = 0;
  bool inSpace_ = false;
  // The stretch being gathered, and its style; and the marks of its bytes,
  // two bits each, four to a byte.
  std::array<char, kStretchBufferBytes> stretch_{};
  std::array<std::uint8_t, (kStretchBufferBytes + 3) / 4> marks_{};
  std::size_t stretchSize_ = 0;
  std::uint16_t style_ = 0;
  // The last glyph gone through, which is told of once what follows it is
  // known; the style it is in and its marks.
  draw::Glyph kept_;
  bool keeping_ = false;
  std::uint16_t keptStyle_ = 0;
  std::uint8_t keptMarks_ = 0;
  std::uint8_t lastMarks_ = 0;  // Of the last byte of text, which a hyphen has.
};

}  // namespace bn::layout
