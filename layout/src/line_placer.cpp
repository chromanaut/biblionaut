#include "layout/line_placer.h"

#include <algorithm>

namespace bn::layout {

namespace {

// What the setter treats as a space between words.
constexpr bool IsSpace(char ch) noexcept { return ch == ' ' || ch == '\t' || ch == '\r'; }

// Whether a byte continues a UTF-8 character that began before it.
constexpr bool GoesOn(char ch) noexcept { return (static_cast<unsigned char>(ch) & 0xC0U) == 0x80U; }

}  // namespace

void LinePlacer::Begin(GlyphSink& sink, std::int32_t pen, std::uint32_t spread, std::uint16_t spaces) noexcept {
  sink_ = &sink;
  pen_ = pen;
  spaces_ = spaces;
  const auto over = static_cast<std::int32_t>(std::min<std::uint32_t>(spread, FaceMeasure::kMostPixels));
  extra_ = spaces_ > 0 ? over / spaces_ : 0;
  leftOver_ = spaces_ > 0 ? over % spaces_ : 0;
  // The amount owed starts at a half, so that a single leftover pixel goes
  // to the middle of the line and not to one end.
  owed_ = spaces_ / 2;
  inSpace_ = false;
  stretchSize_ = 0;
  style_ = 0;
  keeping_ = false;
  keptStyle_ = 0;
  keptMarks_ = 0;
  lastMarks_ = 0;
}

void LinePlacer::Add(std::string_view text, std::uint16_t style, std::uint8_t marks) noexcept {
  if (sink_ == nullptr) {
    return;
  }
  marks &= kMarks;
  for (const char ch : text) {
    if (IsSpace(ch) || ch == '\n') {
      Flush(true);
      std::int32_t by = 0;
      if (!inSpace_) {
        // Each place adds its share of the leftover pixels to the amount
        // owed, and a place receives a pixel when the amount owed reaches a
        // whole pixel.
        owed_ += leftOver_;
        std::int32_t more = 0;
        if (leftOver_ > 0 && owed_ >= spaces_) {
          owed_ -= spaces_;
          more = 1;
        }
        by += extra_ + more;
        inSpace_ = true;
      }
      draw::Glyph space;
      if (ch != '\n' && measure_->GlyphFor(style, ' ', space)) {
        // As wide as the measure says a space is (FaceMeasure::SpaceWidth()).
        by += FaceMeasure::PenStep(space);
      }
      if (by != 0) {
        Move(by, style, marks, true);
      }
      continue;
    }
    inSpace_ = false;
    // A byte that continues a character is in the style the character began
    // in, as in the setter.
    const bool goesOn = GoesOn(ch) && stretchSize_ != 0;
    if (!goesOn && stretchSize_ != 0 && style != style_) {
      Flush(true);
    }
    if (stretchSize_ >= kMostStretchBytes && (!goesOn || stretchSize_ == kStretchBufferBytes)) {
      Flush(true);
    }
    if (stretchSize_ == 0) {
      style_ = style;
    }
    stretch_[stretchSize_] = ch;
    SetMarks(stretchSize_, marks);
    lastMarks_ = marks;
    ++stretchSize_;
  }
}

std::int32_t LinePlacer::End(bool hyphen) noexcept {
  if (sink_ == nullptr) {
    return pen_;
  }
  Flush(false);
  // The last glyph of a line that ends inside a word, where a hyphen is
  // shown, has the hyphen after it, and is kerned with the hyphen.
  draw::Glyph mark;
  const bool shown = hyphen && measure_->HyphenGlyph(style_, mark);
  PlaceKept(shown ? &mark : nullptr);
  if (shown) {
    // In the style and with the marks of the text before it.
    sink_->OnGlyph(mark, pen_, measure_->RiseOf(style_));
    Move(FaceMeasure::PenStep(mark), style_, lastMarks_, false);
  }
  sink_ = nullptr;
  return pen_;
}

void LinePlacer::Flush(bool more) noexcept {
  if (stretchSize_ == 0) {
    return;  // Nothing has come since the previous stretch, whose last glyph has been reported.
  }
  GlyphRun run(*measure_, std::string_view(stretch_.data(), stretchSize_), style_);
  draw::Glyph glyph;
  bool drawn = false;
  std::size_t at = run.At();
  while (run.Next(glyph, drawn)) {
    // A character that is not drawn separates two glyphs as a space does.
    PlaceKept(drawn ? &glyph : nullptr);
    if (drawn) {
      kept_ = glyph;
      keeping_ = true;
      keptStyle_ = style_;
      keptMarks_ = MarksAt(at);
    }
    at = run.At();
  }
  stretchSize_ = 0;
  if (more) {
    PlaceKept(nullptr);
  }
}

void LinePlacer::PlaceKept(const draw::Glyph* next) noexcept {
  if (!keeping_) {
    return;
  }
  sink_->OnGlyph(kept_, pen_, measure_->RiseOf(keptStyle_));
  Move(next != nullptr ? measure_->PenStep(keptStyle_, kept_, *next) : FaceMeasure::PenStep(kept_), keptStyle_,
       keptMarks_, false);
  keeping_ = false;
}

void LinePlacer::Move(std::int32_t by, std::uint16_t style, std::uint8_t marks, bool space) noexcept {
  const std::int32_t from = pen_;
  pen_ += by;
  sink_->OnStep(
      {.from = from, .to = pen_, .rise = measure_->RiseOf(style), .style = style, .marks = marks, .space = space});
}

std::uint8_t LinePlacer::MarksAt(std::size_t at) const noexcept {
  return static_cast<std::uint8_t>((unsigned{marks_[at / 4]} >> ((at % 4) * 2)) & unsigned{kMarks});
}

void LinePlacer::SetMarks(std::size_t at, std::uint8_t marks) noexcept {
  const auto shift = static_cast<unsigned>((at % 4) * 2);
  marks_[at / 4] =
      static_cast<std::uint8_t>((marks_[at / 4] & ~(unsigned{kMarks} << shift)) | (unsigned{marks} << shift));
}

}  // namespace bn::layout
