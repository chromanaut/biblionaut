#include "layout/face_measure.h"

#include <algorithm>

#include "core/text.h"
#include "core/utf8.h"
#include "layout/chapter_pager.h"

namespace bn::layout {

namespace {

constexpr std::uint32_t kHyphen = 0x2010;
constexpr std::uint32_t kHyphenMinus = 0x002D;
constexpr std::uint32_t kSpace = 0x0020;
constexpr std::uint32_t kReplacement = 0xFFFD;  // Drawn for a byte that is not valid UTF-8.

// The characters that are never drawn, in ascending order: those with the
// property Default_Ignorable_Code_Point in DerivedCoreProperties.txt of the
// Unicode Character Database, version 17.0.0.
struct Run {
  std::uint32_t first;
  std::uint32_t last;
};
constexpr std::array<Run, 17> kNeverDrawn = {{
    {0x00AD, 0x00AD},    // The soft hyphen
    {0x034F, 0x034F},    // The combining grapheme joiner
    {0x061C, 0x061C},    // The Arabic letter mark
    {0x115F, 0x1160},    // Hangul fillers
    {0x17B4, 0x17B5},    // Khmer inherent vowels
    {0x180B, 0x180F},    // Mongolian variation selectors and vowel separator
    {0x200B, 0x200F},    // The zero width space, non-joiner and joiner, and the marks of direction
    {0x202A, 0x202E},    // Embeddings and overrides of direction
    {0x2060, 0x206F},    // The word joiner, invisible operators, isolates of direction
    {0x3164, 0x3164},    // The Hangul filler
    {0xFE00, 0xFE0F},    // Variation selectors
    {0xFEFF, 0xFEFF},    // The zero width no-break space, which is also the byte order mark
    {0xFFA0, 0xFFA0},    // The halfwidth Hangul filler
    {0xFFF0, 0xFFF8},    // Not assigned to any character
    {0x1BCA0, 0x1BCA3},  // Shorthand format controls
    {0x1D173, 0x1D17A},  // Musical format controls
    {0xE0000, 0xE0FFF},  // Tags and more variation selectors
}};

// Converts pixels to a width, after limiting them to FaceMeasure::kMostPixels.
std::uint16_t Width(std::uint32_t pixels) noexcept {
  return static_cast<std::uint16_t>(std::min<std::uint32_t>(pixels, FaceMeasure::kMostPixels) *
                                    FaceMeasure::kUnitsToAPixel);
}

}  // namespace

void FaceMeasure::SetFace(std::uint16_t style, draw::Face face) noexcept {
  if (style < kMostStyles) {
    // Only this entry becomes stale: a style without a face uses the kept
    // values of style 0, and not its own.
    SetRunFace(style, {}, 0);
    faces_[style] = face;
    kept_[style].known = false;
    smallCapitals_[style] = Known::kUnknown;
  }
}

void FaceMeasure::SetRunFace(std::uint16_t style, draw::FaceId id, std::uint16_t pixels,
                             std::uint32_t family) noexcept {
  if (source_ && style < kMostStyles) {
    source_->families_[style] = family;
    source_->ids_[style] = id;
    source_->pixels_[style] = pixels;
    source_->spaces_[style].reset();
  }
}

BookShaper* FaceMeasure::Shaper() const noexcept { return source_ ? source_->shaper_ : nullptr; }

ShapedWord FaceMeasure::Shape(std::uint16_t style, std::string_view text, bool draw) const noexcept {
  auto* shaper = Shaper();
  if (!shaper || !shaper->Available() || style >= kMostStyles || source_->pixels_[style] == 0 ||
      LetterSpacingOf(style) != 0 || text.empty()) {
    return {};
  }
  return shaper->Shape(text, source_->families_[style], source_->ids_[style], source_->pixels_[style], draw);
}

const FaceMeasure& FaceMeasure::ForText(std::uint16_t style, std::string_view text) const noexcept {
  if (!source_ || style >= kMostStyles || text.empty()) {
    return *this;
  }
  auto id = source_->ids_[style];
  auto pixels = source_->pixels_[style];
  if (pixels == 0) {
    // ScreenText passes the characters that the interface's face lacks as
    // separate stretches. Use the sans font file for them, at the same size.
    const auto face = FaceOf(style);
    draw::Glyph glyph;
    if (!face.Valid() || face.Role() != draw::FaceRole::kUi || FallbackOf(style).Valid() ||
        face.Find(core::CharacterAt(text, 0).codePoint, glyph)) {
      return *this;
    }
    id = {{draw::FaceRole::kSans}};
    pixels = face.Size();
  }
  const auto forms = Forms(style);
  draw::Face fallback;
  const auto face = source_->ForRun(id, pixels, text, forms, &fallback);
  if (!face.Held() || face.Role() != id.family.kind || face.Size() != pixels || face.Style() != id.style) {
    return *this;
  }
  if (fallback.Valid() && (!fallback.Held() || fallback.Size() != pixels)) {
    return *this;
  }
  source_->scratch_.SetFace(style, face);
  source_->scratch_.SetFallback(style, fallback);
  source_->scratch_.SetSmallCapitals(style, forms.smallCapitals);
  source_->scratch_.SetOldstyleFigures(style, forms.oldstyleFigures);
  source_->scratch_.SetRise(style, RiseOf(style));
  source_->scratch_.SetLetterSpacing(style, LetterSpacingOf(style));
  return source_->scratch_;
}

void FaceMeasure::Prefetch(std::string_view text, std::uint16_t style) noexcept {
  // The limit bounds the work on a long paragraph, most of which may not be on
  // the page.
  if (source_ && style < kMostStyles && source_->pixels_[style] != 0 && !text.empty()) {
    constexpr std::size_t kLookahead = 128;
    source_->Prefetch(source_->ids_[style], source_->pixels_[style],
                      core::Part(text, 0, core::WholeCharacterBytes(text, kLookahead)), Forms(style));
  }
}

void FaceMeasure::SetFallback(draw::Face face) noexcept {
  fallbacks_.fill(face);
  for (Kept& kept : kept_) {
    kept.known = false;
  }
}

void FaceMeasure::SetFallback(std::uint16_t style, draw::Face face) noexcept {
  if (style < kMostStyles) {
    fallbacks_[style] = face;
    kept_[style].known = false;
  }
}

const FaceMeasure::Kept& FaceMeasure::KeptFor(std::uint16_t style) const noexcept {
  const std::size_t own = Own(style);
  Kept& kept = kept_[own];
  if (!kept.known) {
    kept.hasHyphen = HyphenGlyph(style, kept.hyphen);
    kept.firsts = faces_[own].LigatureFirsts() | fallbacks_[own].LigatureFirsts();
    kept.known = true;
  }
  return kept;
}

bool FaceMeasure::HasSmallCapitals(std::size_t own) const noexcept {
  if (smallCapitals_[own] == Known::kUnknown) {
    bool found = false;
    draw::Glyph small;
    for (std::uint32_t letter = 0; letter <= 'z' - 'a' && !found; ++letter) {
      found = faces_[own].Find(draw::kFirstSmallCapital + letter, small);
    }
    smallCapitals_[own] = found ? Known::kYes : Known::kNo;
  }
  return smallCapitals_[own] == Known::kYes;
}

std::size_t FaceMeasure::Own(std::uint16_t style) const noexcept {
  return style < kMostStyles && faces_[style].Valid() ? style : 0;
}

draw::Face FaceMeasure::FaceOf(std::uint16_t style) const noexcept { return faces_[Own(style)]; }

draw::Face FaceMeasure::FallbackOf(std::uint16_t style) const noexcept { return fallbacks_[Own(style)]; }

void FaceMeasure::SetRise(std::uint16_t style, std::int16_t pixels) noexcept {
  if (style < kMostStyles) {
    rises_[style] = pixels;
  }
}

std::int16_t FaceMeasure::RiseOf(std::uint16_t style) const noexcept {
  return IsPictureStyle(style) ? std::int16_t{0} : rises_[Own(style)];
}

void FaceMeasure::SetLetterSpacing(std::uint16_t style, std::int16_t pixels) noexcept {
  if (style < kMostStyles) {
    letterSpacings_[style] = pixels;
  }
}

void FaceMeasure::SetForm(std::uint16_t style, std::uint8_t form, bool on) noexcept {
  if (style < kMostStyles) {
    const std::uint32_t forms = forms_[style];
    forms_[style] = static_cast<std::uint8_t>(on ? forms | std::uint32_t{form} : forms & ~std::uint32_t{form});
  }
}

bool FaceMeasure::HasForm(std::uint16_t style, std::uint8_t form) const noexcept {
  return style < kMostStyles && (std::uint32_t{forms_[style]} & std::uint32_t{form}) != 0;
}

void FaceMeasure::SetSmallCapitals(std::uint16_t style, bool small) noexcept { SetForm(style, kSmallCapitals, small); }

bool FaceMeasure::SmallCapitalsOf(std::uint16_t style) const noexcept { return HasForm(style, kSmallCapitals); }

void FaceMeasure::SetOldstyleFigures(std::uint16_t style, bool oldstyle) noexcept {
  SetForm(style, kOldstyleFigures, oldstyle);
}

bool FaceMeasure::OldstyleFiguresOf(std::uint16_t style) const noexcept { return HasForm(style, kOldstyleFigures); }

bool FaceMeasure::Drawn(std::uint32_t codePoint) noexcept {
  // For nearly all of a book's text, the loop ends at the first run.
  for (const Run& run : kNeverDrawn) {
    if (codePoint <= run.last) {
      return codePoint < run.first;
    }
  }
  return true;
}

bool FaceMeasure::GlyphFor(std::uint16_t style, std::uint32_t codePoint, draw::Glyph& glyph) const noexcept {
  if (!Drawn(codePoint)) {
    return false;
  }
  const std::size_t own = Own(style);
  // Never use the fallback's small capitals. In a face without small capitals,
  // use full capitals, because a book may have lowercased a name in order to
  // show it in small capitals (CSS `text-transform`).
  const auto form = Forms(style).Code(codePoint);
  if (form != codePoint && faces_[own].Find(form, glyph)) {
    return true;
  }
  if (form != codePoint && codePoint >= 'a' && codePoint <= 'z') {
    const std::uint32_t capital = codePoint - 'a' + 'A';
    if (!HasSmallCapitals(own) && (faces_[own].Find(capital, glyph) || fallbacks_[own].Find(capital, glyph))) {
      return true;
    }
  }
  return faces_[own].Find(codePoint, glyph) || fallbacks_[own].Find(codePoint, glyph) || faces_[own].Missing(glyph);
}

bool FaceMeasure::HyphenGlyph(std::uint16_t style, draw::Glyph& glyph) const noexcept {
  const draw::Face& face = faces_[Own(style)];
  return face.Find(kHyphen, glyph) || face.Find(kHyphenMinus, glyph) || GlyphFor(style, kHyphenMinus, glyph);
}

std::size_t FaceMeasure::Join(std::uint16_t style, std::span<const draw::Glyph> glyphs,
                              draw::Glyph& ligature) const noexcept {
  // Each face joins only its own glyphs, so at most one of the two faces can
  // have a ligature for these glyphs.
  const std::size_t own = Own(style);
  const std::size_t joined = faces_[own].Ligature(glyphs, ligature);
  return joined != 0 ? joined : fallbacks_[own].Ligature(glyphs, ligature);
}

std::uint16_t FaceMeasure::PenStep(std::uint16_t style, const draw::Glyph& glyph,
                                   const draw::Glyph& next) const noexcept {
  // Each face kerns only its own glyphs, so at most one of the two faces can
  // kern these two.
  const std::size_t own = Own(style);
  std::int8_t kerning = faces_[own].Kern(glyph, next);
  if (kerning == 0) {
    kerning = fallbacks_[own].Kern(glyph, next);
  }
  const std::int32_t quarters = std::int32_t{glyph.advance} + std::int32_t{kerning};
  const std::uint16_t step =
      Rounded((quarters * (kMovesToAPixel / kUnitsToAPixel)) + glyph.rightMoved - next.leftMoved);
  const bool onGlyph = next.advance == 0;
  const bool inGap = Blank(glyph) && Blank(next);
  return onGlyph || inGap ? step : Spaced(step, LetterSpacingOf(style));
}

void FaceMeasure::Put(Pen& pen, std::uint16_t style, const draw::Glyph& glyph) const noexcept {
  pen.pixels = PenAfter(pen, style, &glyph);
  pen.last = glyph;
  pen.has = true;
}

void FaceMeasure::PutNothing(Pen& pen, std::uint16_t style) const noexcept {
  if (pen.has) {
    pen.pixels += PenStep(style, pen.last);
    pen.has = false;
  }
}

std::uint32_t FaceMeasure::PenAfter(const Pen& pen, std::uint16_t style, const draw::Glyph* next) const noexcept {
  if (!pen.has) {
    return pen.pixels;
  }
  return pen.pixels + (next != nullptr ? PenStep(style, pen.last, *next) : PenStep(style, pen.last));
}

std::uint32_t FaceMeasure::BeforeCut(Pen whole, GlyphRun rest, std::string_view text, std::size_t cut,
                                     std::uint16_t style) const noexcept {
  // Walk the glyphs of the text from the cut onward (`apart`) and those of the
  // whole text after the ligature (`rest`), always advancing the one that is
  // behind. Once both are at the same byte, their remaining glyphs are equal.
  GlyphRun apart(*this, core::Part(text, cut, text.size()), style);
  Pen fresh;
  draw::Glyph glyph;
  bool drawn = false;
  const std::uint32_t beforeLigature = whole.pixels;
  for (std::size_t glyphs = 0;; ++glyphs) {
    const std::size_t freshAt = cut + apart.At();
    if (freshAt == rest.At()) {
      break;
    }
    if (glyphs == kMostGlyphsApart) {
      // Stop, and count the whole ligature in the text after the cut. The
      // counted width of that text is then never less than its drawn width.
      return beforeLigature;
    }
    const bool freshBehind = freshAt < rest.At();
    Pen& pen = freshBehind ? fresh : whole;
    if (!(freshBehind ? apart : rest).Next(glyph, drawn)) {
      break;
    }
    if (drawn) {
      Put(pen, style, glyph);
    } else {
      PutNothing(pen, style);
    }
  }
  // The next glyph, which is the same for both.
  const bool more = rest.Next(glyph, drawn) && drawn;
  const draw::Glyph* next = more ? &glyph : nullptr;
  const std::uint32_t all = PenAfter(whole, style, next);
  const std::uint32_t after = PenAfter(fresh, style, next);
  return all > after ? all - after : 0;
}

void FaceMeasure::Measure(std::string_view text, std::uint16_t style, std::span<const std::uint8_t> ends,
                          std::span<std::uint16_t> widths, std::span<std::uint16_t> hyphens,
                          std::span<std::uint16_t> lineEnds) noexcept {
  bytesMeasured_ += text.size();
  const std::size_t pieces = ends.size() < widths.size() ? ends.size() : widths.size();
  // The pager represents a picture that is alone on a line as kPictureByte in
  // the style of the text, which the face draws as its glyph for a missing
  // character. Ask Placeholder() for that glyph's advance, because ForText()
  // could open the TrueType file, or replace a face that the source has
  // prepared, for this one glyph.
  if (source_ && style < kMostStyles && source_->pixels_[style] != 0 && pieces == 1 && ends.front() == 1 &&
      !text.empty() && text.front() == ChapterPager::kPictureByte) {
    draw::Glyph glyph;
    if (source_->Placeholder(source_->ids_[style], source_->pixels_[style], glyph)) {
      widths.front() = Width(PenStep(style, glyph));
      std::ranges::fill(hyphens, std::uint16_t{0});
      std::ranges::fill(lineEnds, std::uint16_t{0});
      return;
    }
  }
  if (IsPictureStyle(style)) {
    std::size_t from = 0;
    for (std::size_t piece = 0; piece < pieces; ++piece) {
      std::uint32_t count = 0;
      for (; from < ends[piece] && from < text.size(); ++from) {
        count += core::ContinuesCharacter(text[from]) ? 0U : 1U;
      }
      widths[piece] = static_cast<std::uint16_t>(
          std::min<std::uint32_t>(count * PictureWidth(style), std::uint32_t{kMostPixels} * kUnitsToAPixel));
    }
    std::ranges::fill(hyphens, std::uint16_t{0});
    std::ranges::fill(lineEnds, std::uint16_t{0});
    return;
  }
  // Ignore the text after the last piece, so that it does not affect the
  // kerning or the ligatures before it.
  const auto cutOf = [&](std::size_t piece) { return ends[piece] < text.size() ? ends[piece] : text.size(); };
  std::size_t furthest = 0;
  for (std::size_t piece = 0; piece < pieces; ++piece) {
    furthest = std::max<std::size_t>(furthest, cutOf(piece));
  }
  const std::string_view stretch = core::Part(text, 0, furthest);

  if (pieces != 0 && Shaper()) {
    // Shape the text before each cut separately, because a line end there can
    // change the glyphs before it and their advances.
    std::uint32_t given = 0;
    bool complete = true;
    for (std::size_t i = 0; i < pieces; ++i) {
      const auto shaped = Shape(style, core::First(stretch, cutOf(i)), false);
      if (!shaped.ready || shaped.pixels < given) {
        complete = false;
        break;
      }
      widths[i] = Width(shaped.pixels - given);
      given = shaped.pixels;
    }
    if (complete) {
      std::ranges::fill(lineEnds, std::uint16_t{0});
      if (!hyphens.empty()) {
        draw::Glyph mark;
        const auto& face = ForText(style, "-");
        std::ranges::fill(hyphens, face.HyphenGlyph(style, mark) ? Width(face.PenStep(style, mark)) : std::uint16_t{0});
      }
      return;
    }
  }
  ForText(style, stretch).MeasureStretch(stretch, style, ends.first(pieces), widths, hyphens, lineEnds);
}

void FaceMeasure::MeasureStretch(std::string_view stretch, std::uint16_t style, std::span<const std::uint8_t> ends,
                                 std::span<std::uint16_t> widths, std::span<std::uint16_t> hyphens,
                                 std::span<std::uint16_t> lineEnds) const noexcept {
  const auto pieces = ends.size();
  const auto cutOf = [&](std::size_t piece) { return std::min<std::size_t>(ends[piece], stretch.size()); };
  const Kept& kept = KeptFor(style);
  const draw::Glyph* hyphen = kept.hasHyphen ? &kept.hyphen : nullptr;
  const std::uint32_t hyphenStep = hyphen != nullptr ? PenStep(style, *hyphen) : 0;

  // Writes the values of the next piece. `given` is the sum of the widths
  // written so far. The parameters are widths of the text up to the piece's
  // end: `before` if more text follows, `hyphened` with a hyphen, and `alone`
  // if a line ends there without one.
  std::size_t piece = 0;
  std::uint32_t given = 0;
  const auto give = [&](std::uint32_t before, std::uint32_t hyphened, std::uint32_t alone) {
    const std::uint32_t upTo = std::max(before, given);
    widths[piece] = Width(upTo - given);
    if (piece < hyphens.size()) {
      hyphens[piece] = Width(hyphened > upTo ? hyphened - upTo : 0);
    }
    if (piece < lineEnds.size()) {
      lineEnds[piece] = Width(alone > upTo ? alone - upTo : 0);
    }
    given = upTo;
    ++piece;
  };

  GlyphRun run(*this, stretch, style);
  Pen pen;
  while (piece < pieces) {
    const std::size_t begin = run.At();
    draw::Glyph glyph;
    bool drawn = false;
    const bool more = run.Next(glyph, drawn);
    const std::uint32_t reached = PenAfter(pen, style, more && drawn ? &glyph : nullptr);
    // The pieces that end where this glyph begins. The previous glyph is kerned
    // with this glyph if both are on one line, and with the hyphen if a line
    // ends between them.
    while (piece < pieces && cutOf(piece) <= begin) {
      give(reached, PenAfter(pen, style, hyphen) + hyphenStep, PenAfter(pen, style, nullptr));
    }
    if (!more) {
      break;
    }
    // The pieces that end inside this glyph, which is then a ligature. If a
    // line ends there, the letters before the cut and the letters after it form
    // their own ligatures. (If a cut is inside a character, the measure counts
    // the bytes on both sides as invalid UTF-8, as they would be drawn.)
    while (piece < pieces && cutOf(piece) < run.At()) {
      const std::size_t cut = cutOf(piece);
      Pen head = pen;
      GlyphRun letters(*this, core::Part(stretch, begin, cut), style);
      draw::Glyph letter;
      bool letterDrawn = false;
      while (letters.Next(letter, letterDrawn)) {
        if (letterDrawn) {
          Put(head, style, letter);
        } else {
          PutNothing(head, style);
        }
      }
      Pen whole;
      whole.pixels = reached;
      whole.last = glyph;
      whole.has = drawn;
      give(BeforeCut(whole, run, stretch, cut, style), PenAfter(head, style, hyphen) + hyphenStep,
           PenAfter(head, style, nullptr));
    }
    pen.pixels = reached;
    pen.has = drawn;
    if (drawn) {
      pen.last = glyph;
    }
  }
}

std::uint16_t FaceMeasure::SpaceWidth(std::uint16_t style) noexcept {
  if (IsPictureStyle(style)) {
    style = 0;
  }
  return Width(SpaceStep(style));
}

std::uint16_t FaceMeasure::SpaceStep(std::uint16_t style) const noexcept {
  draw::Glyph glyph;
  if (source_ && style < kMostStyles && source_->pixels_[style] != 0) {
    if (source_->families_[style] != 0) {
      const auto space = Shape(style, " ", false);
      if (space.ready) {
        return space.pixels;
      }
    }
    auto& space = source_->spaces_[style];
    if (!space) {
      const auto metrics = source_->Metrics(source_->ids_[style], source_->pixels_[style]);
      if (metrics.height != 0) {
        space = metrics.spaceAdvance;
      }
    }
    if (space) {
      glyph.advance = *space;
      return PenStep(style, glyph);
    }
  }
  return GlyphFor(style, kSpace, glyph) ? PenStep(style, glyph) : 0;
}

GlyphRun::GlyphRun(const FaceMeasure& measure, std::string_view text, std::uint16_t style) noexcept
    : measure_(&measure), text_(text), style_(style), marks_(measure.JoinMarks(style)) {}

void GlyphRun::LookAhead(std::size_t wanted) noexcept {
  while (waiting_ < wanted && read_ < text_.size()) {
    const core::Character character = core::CharacterAt(text_, read_);
    bytes_[waiting_] = static_cast<std::uint8_t>(character.bytes);
    drawn_[waiting_] =
        measure_->GlyphFor(style_, character.good ? character.codePoint : kReplacement, glyphs_[waiting_]);
    read_ += character.bytes;
    ++waiting_;
  }
}

bool GlyphRun::Next(draw::Glyph& glyph, bool& drawn) noexcept {
  LookAhead(1);
  if (waiting_ == 0) {
    return false;
  }
  drawn = drawn_[0];
  std::size_t taken = 1;
  if (drawn) {
    glyph = glyphs_[0];
    if (((marks_ >> (glyph.index & 63U)) & 1U) != 0) {
      // A ligature cannot include a character that is not drawn, or any
      // character after it.
      LookAhead(kMostJoined);
      std::size_t together = 1;
      while (together < waiting_ && drawn_[together]) {
        ++together;
      }
      draw::Glyph ligature;
      const std::size_t joined =
          together > 1 ? measure_->Join(style_, std::span<const draw::Glyph>(glyphs_).first(together), ligature) : 0;
      if (joined > 1 && joined <= together) {
        glyph = ligature;
        taken = joined;
      }
    }
  }
  for (std::size_t i = 0; i < taken; ++i) {
    at_ += bytes_[i];
  }
  for (std::size_t i = taken; i < waiting_; ++i) {
    glyphs_[i - taken] = glyphs_[i];
    bytes_[i - taken] = bytes_[i];
    drawn_[i - taken] = drawn_[i];
  }
  waiting_ -= taken;
  return true;
}

}  // namespace bn::layout
