#include "layout/line_placer.h"

#include <algorithm>

#include "core/text.h"
#include "core/utf8.h"
#include "unicode/composition.h"

namespace bn::layout {

namespace {

// Where Unicode's canonical combining classes put the marks that the placer puts
// on their letters.
constexpr std::uint8_t kThrough = 1;
constexpr std::uint8_t kJoinedBelow = 202;  // A cedilla and an ogonek, among others.
constexpr std::uint8_t kBelow = 220;
constexpr std::uint8_t kAbove = 230;
constexpr std::uint8_t kBelowTwo = 233;  // Below its letter and the next one.
constexpr std::uint8_t kAboveTwo = 234;
constexpr std::uint8_t kIotaSubscript = 240;

// How many rows up an italic stroke rises for each pixel that it leans to the
// right, which decides how far from the middle of a slanted letter a mark goes.
// Noto's italics lean 12 degrees, a pixel in 4.7 rows.
constexpr std::int32_t kItalicRowsToAPixel = 5;

}  // namespace

void LinePlacer::Begin(GlyphSink& sink, std::int32_t pen, std::uint32_t spread, std::uint16_t spaces) noexcept {
  ordering_ = nullptr;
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
  afterPicture_ = false;
}

void LinePlacer::OrderLine(bool rightToLeft) noexcept {
  auto* shaper = measure_->Shaper();
  if (shaper && shaper->Available()) {
    ordering_ = shaper;
    ordering_->BeginLine(rightToLeft);
  }
}

void LinePlacer::Replay(bool reorder) noexcept {
  if (!ordering_) {
    return;
  }
  const auto fragments = ordering_->FinishLine(reorder);
  ordering_ = nullptr;
  for (const auto& fragment : fragments) {
    PlaceText(fragment.text, fragment.style, fragment.marks);
  }
}

void LinePlacer::Add(std::string_view text, std::uint16_t style, std::uint8_t marks) noexcept {
  if (sink_ == nullptr) {
    return;
  }
  marks &= kMarks;
  if (ordering_) {
    if (!IsPictureStyle(style) && ordering_->Append({text, style, marks})) {
      return;
    }
    Replay(false);
  }
  PlaceText(text, style, marks);
}

void LinePlacer::PlaceText(std::string_view text, std::uint16_t style, std::uint8_t marks) noexcept {
  for (const char ch : text) {
    if (ParagraphSetter::IsSpace(ch) || ch == '\n') {
      afterPicture_ = false;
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
      // A space in a style that stands for a picture is as wide as in style 0.
      const std::uint16_t spaced = IsPictureStyle(style) ? std::uint16_t{0} : style;
      if (ch != '\n') {
        by += measure_->SpaceStep(spaced);
      }
      if (by != 0) {
        Move(by, spaced, marks, true);
      }
      continue;
    }
    inSpace_ = false;
    // A byte that continues a character is in the style the character began
    // in, as in the setter.
    const bool goesOn = core::ContinuesCharacter(ch) && stretchSize_ != 0;
    if (core::ContinuesCharacter(ch) && (afterPicture_ || (!goesOn && IsPictureStyle(style)))) {
      // It continues a picture, or begins nothing in a picture's style: no
      // width, and, as after a picture, no hyphen.
      afterPicture_ = true;
      continue;
    }
    if (IsPictureStyle(style) && !goesOn) {
      // A picture: what comes before it is drawn first, and nothing is kerned
      // with it.
      Flush(true);
      sink_->OnPicture(pen_, static_cast<std::uint16_t>(PictureWidth(style) / FaceMeasure::kUnitsToAPixel));
      Move(PictureWidth(style) / FaceMeasure::kUnitsToAPixel, style, marks, false);
      lastMarks_ = marks;
      afterPicture_ = true;
      continue;
    }
    afterPicture_ = false;
    if (!goesOn && stretchSize_ != 0 && style != style_) {
      Flush(true);
    }
    if (stretchSize_ >= kMostStretchBytes && (!goesOn || stretchSize_ == kStretchBufferBytes)) {
      Flush(true);
    }
    if (stretchSize_ == 0 && !goesOn) {
      style_ = style;  // A byte that continues a character keeps the character's style.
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
  Replay(!hyphen);
  const auto& measure = Flush(false);
  // The last glyph of a line that ends inside a word, where a hyphen is
  // shown, has the hyphen after it, and is kerned with the hyphen.
  draw::Glyph mark;
  const bool shown = hyphen && !afterPicture_ && measure.HyphenGlyph(style_, mark);
  PlaceKept(measure, shown ? &mark : nullptr);
  if (shown) {
    // In the style and with the marks of the text before it.
    sink_->OnGlyph(mark, pen_, measure_->RiseOf(style_));
    Move(measure.PenStep(style_, mark), style_, lastMarks_, false);
  }
  sink_ = nullptr;
  return pen_;
}

const FaceMeasure& LinePlacer::Flush(bool more) noexcept {
  if (stretchSize_ == 0) {
    return *measure_;  // Nothing has come since the previous stretch, whose last glyph has been reported.
  }
  const std::string_view text(stretch_.data(), stretchSize_);
  const auto shaped = measure_->Shape(style_, text, true);
  if (shaped.ready) {
    const auto rise = measure_->RiseOf(style_);
    const auto origin = pen_;
    if (shaped.ink.empty() && shaped.pixels != 0) {
      // The page may run out of picture space after measuring the
      // word. Keep the line's geometry and show one missing glyph.
      draw::Glyph placeholder;
      if (measure_->FaceOf(style_).Find(0xfffd, placeholder)) {
        sink_->OnGlyph(placeholder, origin, rise);
      }
      Move(shaped.pixels, style_, MarksAt(0), false);
    }
    for (const auto& placed : shaped.ink) {
      sink_->OnGlyph(placed.glyph, origin + placed.x, rise + placed.y);
      Move(origin + placed.advance - pen_, style_, MarksAt(placed.cluster < stretchSize_ ? placed.cluster : 0), false);
    }
    stretchSize_ = 0;
    return more ? *measure_ : measure_->ForText(style_, "-");
  }
  const auto& measure = measure_->ForText(style_, text);
  GlyphRun run(measure, text, style_);
  draw::Glyph glyph;
  bool drawn = false;
  std::size_t at = run.At();
  std::size_t keptAt = at;
  while (run.Next(glyph, drawn)) {
    const bool mark = drawn && glyph.advance == 0;
    if (mark) {
      FindLetter(core::Part(text, keptAt, at));
    }
    // A character that is not drawn separates two glyphs as a space does.
    PlaceKept(measure, drawn ? &glyph : nullptr);
    if (mark) {
      PutOnLetter(measure, glyph, core::CharacterAt(text, at).codePoint);
    }
    if (drawn) {
      kept_ = glyph;
      keeping_ = true;
      keptStyle_ = style_;
      keptMarks_ = MarksAt(at);
      keptAt = at;
    }
    at = run.At();
  }
  stretchSize_ = 0;
  if (more) {
    PlaceKept(measure, nullptr);
  }
  return measure;
}

void LinePlacer::FindLetter(std::string_view characters) noexcept {
  if (keeping_ && kept_.advance == 0) {
    return;
  }
  hasLetter_ = keeping_;
  if (!keeping_) {
    return;
  }
  // The columns of a ligature are its letters' in equal shares: its last
  // letter's middle is half a share before its right edge.
  const auto letters = std::ranges::count_if(characters, [](char ch) { return !core::ContinuesCharacter(ch); });
  const std::int32_t width = kept_.width != 0 ? kept_.width : kept_.advance / FaceMeasure::kUnitsToAPixel;
  letter_ = {.middle = (2 * (pen_ + kept_.left + width)) -
                       (width / std::max<std::int32_t>(static_cast<std::int32_t>(letters), 1)),
             .middleRow = (2 * kept_.top) - kept_.height,
             .top = kept_.top,
             .bottom = kept_.top - kept_.height};
}

void LinePlacer::PutOnLetter(const FaceMeasure& measure, const draw::Glyph& mark, std::uint32_t character) noexcept {
  across_ = 0;
  up_ = 0;
  if (!hasLetter_) {
    return;
  }
  const std::uint8_t place = unicode::CombiningClass(character);
  const bool above = place == kAbove || place == kAboveTwo;
  const bool below = place == kBelow || place == kJoinedBelow || place == kBelowTwo || place == kIotaSubscript;
  if (!above && !below && place != kThrough) {
    return;
  }
  const draw::Face face = measure.FaceOf(style_);
  const std::int32_t bottom = mark.top - mark.height;
  // A mark that would touch its letter moves too: a font leaves a row or more
  // between an x and most marks above it, and that much is left here.
  if (above && bottom <= letter_.top) {
    up_ = letter_.top - std::min<std::int32_t>(face.XHeight(), bottom);
  } else if (below && mark.top >= letter_.bottom) {
    up_ = std::min<std::int32_t>(letter_.bottom, 0);
  }
  if (place != kAboveTwo && place != kBelowTwo) {
    std::int32_t middle = letter_.middle;
    if ((face.Style() & draw::kItalic) != 0) {
      middle += ((2 * (mark.top + up_)) - mark.height - letter_.middleRow) / kItalicRowsToAPixel;
    }
    // Twice the distance from the middle of the mark's picture, drawn at the
    // pen, to there. It does not depend on where the pen is in the line, so a
    // mark is in the same place on every such letter.
    across_ = (middle - (2 * (pen_ + mark.left)) - mark.width) / 2;
  }
  letter_.top = std::max<std::int32_t>(letter_.top, mark.top + up_);
  letter_.bottom = std::min<std::int32_t>(letter_.bottom, bottom + up_);
}

void LinePlacer::PlaceKept(const FaceMeasure& measure, const draw::Glyph* next) noexcept {
  if (!keeping_) {
    return;
  }
  const bool mark = kept_.advance == 0;
  sink_->OnGlyph(kept_, pen_ + (mark ? across_ : 0), measure_->RiseOf(keptStyle_) + (mark ? up_ : 0));
  Move(next != nullptr ? measure.PenStep(keptStyle_, kept_, *next) : measure.PenStep(keptStyle_, kept_), keptStyle_,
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
