#include "layout/line_placer.h"

#include <algorithm>

namespace bn::layout {

namespace {

// What the setter takes as a space between words.
constexpr bool IsSpace(char ch) noexcept { return ch == ' ' || ch == '\t' || ch == '\r'; }

// Whether a byte goes on with a character of UTF-8 that began before it.
constexpr bool GoesOn(char ch) noexcept { return (static_cast<unsigned char>(ch) & 0xC0U) == 0x80U; }

}  // namespace

void LinePlacer::Begin(GlyphSink& sink, std::int32_t pen, std::uint32_t spread, std::uint16_t spaces) noexcept {
  sink_ = &sink;
  pen_ = pen;
  spaces_ = spaces;
  const auto over = static_cast<std::int32_t>(std::min<std::uint32_t>(spread, FaceMeasure::kMostPixels));
  extra_ = spaces_ > 0 ? over / spaces_ : 0;
  leftOver_ = spaces_ > 0 ? over % spaces_ : 0;
  // What is owed begins at a half, so that one pixel over goes to the
  // middle of the line and not to an end of it.
  owed_ = spaces_ / 2;
  inSpace_ = false;
  stretchSize_ = 0;
  style_ = 0;
  keeping_ = false;
  keptStyle_ = 0;
}

void LinePlacer::Add(std::string_view text, std::uint16_t style) noexcept {
  if (sink_ == nullptr) {
    return;
  }
  for (const char ch : text) {
    if (IsSpace(ch) || ch == '\n') {
      Flush(true);
      if (!inSpace_) {
        // The pixels left over are owed a share at each place, and a place
        // has one when what is owed has come to a whole pixel.
        owed_ += leftOver_;
        std::int32_t more = 0;
        if (leftOver_ > 0 && owed_ >= spaces_) {
          owed_ -= spaces_;
          more = 1;
        }
        pen_ += extra_ + more;
        inSpace_ = true;
      }
      draw::Glyph space;
      if (ch != '\n' && measure_->GlyphFor(style, ' ', space)) {
        // As wide as the measure says a space is (FaceMeasure::SpaceWidth()).
        pen_ += FaceMeasure::PenStep(space);
      }
      continue;
    }
    inSpace_ = false;
    // A byte that goes on with a character is in the style the character
    // began in, as the setter has it.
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
    ++stretchSize_;
  }
}

std::int32_t LinePlacer::End(bool hyphen) noexcept {
  if (sink_ == nullptr) {
    return pen_;
  }
  Flush(false);
  // The last glyph of a line that ends inside a word, where a hyphen is
  // shown, has the hyphen after it, and is kerned with that.
  draw::Glyph mark;
  const bool shown = hyphen && measure_->HyphenGlyph(style_, mark);
  PlaceKept(shown ? &mark : nullptr);
  if (shown) {
    sink_->OnGlyph(mark, pen_, measure_->RiseOf(style_));
    pen_ += FaceMeasure::PenStep(mark);
  }
  sink_ = nullptr;
  return pen_;
}

void LinePlacer::Flush(bool more) noexcept {
  if (stretchSize_ == 0) {
    return;  // Nothing has come since the stretch before, whose last glyph has been told of.
  }
  GlyphRun run(*measure_, std::string_view(stretch_.data(), stretchSize_), style_);
  draw::Glyph glyph;
  bool drawn = false;
  while (run.Next(glyph, drawn)) {
    // What is not drawn comes between two glyphs as a space does.
    PlaceKept(drawn ? &glyph : nullptr);
    if (drawn) {
      kept_ = glyph;
      keeping_ = true;
      keptStyle_ = style_;
    }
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
  pen_ += next != nullptr ? measure_->PenStep(keptStyle_, kept_, *next) : FaceMeasure::PenStep(kept_);
  keeping_ = false;
}

}  // namespace bn::layout
