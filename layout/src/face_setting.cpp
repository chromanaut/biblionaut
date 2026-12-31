#include "layout/face_setting.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <string_view>
#include <utility>

#include "core/utf8.h"
#include "draw/letter.h"
#include "epub/css.h"
#include "epub/style_values.h"
#include "layout/font_resolver.h"
#include "layout/picture_shape.h"

namespace bn::layout {

namespace {

using draw::FaceRole;

// The setting adds up a length in parts of a pixel this small, so that each of
// its three amounts is a whole number of parts.
constexpr std::int64_t kPartsToAPixel = 6400;

// The numbers that a block's record uses for its lines' alignment.
constexpr std::uint8_t kAlignLeft = epub::AlignNumber(epub::StyleAlign::kLeft);
constexpr std::uint8_t kAlignRight = epub::AlignNumber(epub::StyleAlign::kRight);
constexpr std::uint8_t kAlignCentre = epub::AlignNumber(epub::StyleAlign::kCenter);
constexpr std::uint8_t kAlignJustified = epub::AlignNumber(epub::StyleAlign::kJustify);
constexpr std::uint8_t kAlignStart = epub::AlignNumber(epub::StyleAlign::kStart);
constexpr std::uint8_t kAlignEnd = epub::AlignNumber(epub::StyleAlign::kEnd);

std::uint16_t Held(std::int64_t value, std::int64_t least, std::int64_t most) noexcept {
  return static_cast<std::uint16_t>(std::clamp<std::int64_t>(value, least, most));
}

// Reads the UTF-8 character at the front of `text` and removes it from `text`.
// Returns false for a character that is truncated or invalid.
bool TakeCharacter(std::string_view& text, std::uint32_t& codePoint) noexcept {
  const core::Character character = core::CharacterAt(text, 0);
  if (!character.good) {
    return false;
  }
  codePoint = character.codePoint;
  text.remove_prefix(character.bytes);
  return true;
}

}  // namespace

std::uint32_t GapCost(std::uint16_t thousandths, std::uint16_t size) noexcept {
  const std::uint64_t gap = (std::uint64_t{size} * FaceMeasure::kUnitsToAPixel * thousandths) / 1000;
  return static_cast<std::uint32_t>(std::min<std::uint64_t>(gap * gap, std::numeric_limits<std::uint32_t>::max()));
}

FaceSetting::FaceSetting(draw::FontImage& image, FaceMeasure& measure, std::span<const std::uint8_t> families) noexcept
    : image_(image), catalog_(image, families), measure_(measure) {}

bool FaceSetting::Choose(const ReadingChoices& choices) noexcept {
  return Choose(choices, {choices.kind == FaceRole::kSans ? FaceRole::kSans : FaceRole::kSerif, choices.family});
}

bool FaceSetting::Choose(const ReadingChoices& choices, draw::FamilyId family) noexcept {
  capStep_ = 0;
  choices_ = choices;
  family_ = family;
  choices_.family = family_.number;
  choices_.kind = family_.kind;
  choices_.pageWidth = std::min<std::uint16_t>(choices_.pageWidth, FaceMeasure::kMostPixels);
  itemIn_ = 0;
  characterWidth_ = 0;
  Forget();

  stepCount_ = family.kind == FaceRole::kSerif || family.kind == FaceRole::kSans ? catalog_.Sizes(family, steps_) : 0;
  size_ = 0;
  const auto range = BodySizes();
  auto* runs = measure_.RunFaces();
  fileReading_ = stepCount_ == 0 && runs != nullptr && range.Valid() && runs->RunSizes().Valid();
  if (fileReading_) {
    // Only the emergency face follows installed steps. Every normal run
    // gets its identity and its exact size from the file source.
    stepCount_ = catalog_.Sizes({FaceRole::kUi}, steps_);
    if (runs->Metrics({family}, std::clamp(choices.size, range.first, range.last)).height == 0) {
      stepCount_ = 0;
    }
  }
  if (stepCount_ == 0) {
    return false;
  }
  if (range.Valid()) {
    size_ = std::clamp(choices.size, range.first, range.last);
    if (paragraph_) {
      paragraph_->ChooseBody(size_);
    }
  } else {
    size_ = NearestStep(std::uint64_t{choices.size} * 1000U);
  }
  return true;
}

void FaceSetting::Forget() noexcept {
  for (std::size_t i = 0; i < kMostFaces; ++i) {
    numbers_[i] = Number{};
    measure_.SetFace(static_cast<std::uint16_t>(i), draw::Face{});
    measure_.SetFallback(static_cast<std::uint16_t>(i), draw::Face{});
  }
}

std::uint16_t FaceSetting::StepFor(std::uint16_t blockSize, std::uint16_t runSize) const noexcept {
  return NearestStep((std::uint64_t{size_} * blockSize * runSize) / 1000U);
}

std::uint16_t FaceSetting::NearestStep(std::uint64_t wanted) const noexcept {
  if (stepCount_ == 0) {
    return 0;
  }
  // The steps are in ascending order, so the first of equally near steps is the
  // smallest.
  std::uint16_t nearest = steps_[0];
  std::uint64_t least = UINT64_MAX;
  for (std::size_t i = 0; i < stepCount_; ++i) {
    const std::uint64_t step = std::uint64_t{steps_[i]} * 1000U;
    const std::uint64_t apart = step > wanted ? step - wanted : wanted - step;
    if (apart < least) {
      least = apart;
      nearest = steps_[i];
    }
  }
  return nearest;
}

std::uint16_t FaceSetting::RunSize(draw::FaceId id, std::uint16_t block, std::uint16_t run) const noexcept {
  auto* runs = measure_.RunFaces();
  if (!runs || id.family.number != 0 || !runs->BodySizes(family_).Valid()) {
    return 0;
  }
  const auto pixels = (std::uint64_t{size_} * block * run + 500000U) / 1000000U;
  if (fileReading_) {
    const auto range = runs->RunSizes();
    return static_cast<std::uint16_t>(std::clamp<std::uint64_t>(pixels, range.first, range.last));
  }
  if (pixels == 0 || pixels > UINT16_MAX) {
    return 0;
  }
  const auto size = static_cast<std::uint16_t>(pixels);
  return runs->Metrics(id, size).height != 0 ? size : 0;
}

std::uint16_t FaceSetting::BlockSize(std::uint16_t scale) const noexcept {
  const auto size = RunSize({family_}, scale, 1000);
  return size != 0 ? size : StepFor(scale, 1000);
}

FaceSetting::Which FaceSetting::FaceFor(const epub::SegmentBlock& block, const epub::RunStyle& run) const noexcept {
  if (stepCount_ == 0) {
    return Which{};
  }
  const auto size = StepFor(block.style.size, run.size);
  const auto face = fileReading_ ? std::optional{measure_.RunFaces()->Resolve(RequestRun(family_, choices_.body, run))}
                                 : ResolveRun(catalog_, family_, choices_.body, run, size);
  if (!face) {
    return {};
  }
  const bool smallCaps = (run.bits & epub::kTextSmallCaps) != 0;
  const bool oldstyle = (run.bits & epub::kTextOldstyleFigures) != 0;
  // The run source checks substitutions for the characters actually
  // used. A request for old-style figures also applies to plain prose.
  const auto pixels = RunSize(*face, block.style.size, run.size);
  // Keep the selected reading face for body prose. Preserve the book's
  // contrasting faces and headings. A script missing from the reading
  // face can still request a fallback even without an explicit name.
  const bool distinct = face->family.kind != family_.kind ||
                        block.kind == std::to_underlying(epub::SegmentBlockKind::kHeading) ||
                        run.familyClass == std::to_underlying(epub::CssFamilyClass::kScript);
  return {.face = *face,
          .size = size,
          .rise = RiseOf(block, run),
          .smallCapitals = smallCaps,
          .oldstyleFigures = oldstyle,
          .letterSpacing = LetterSpacingOf(block, run, pixels != 0 ? pixels : size),
          .runSize = pixels,
          .familyKey = measure_.Shaper() ? measure_.Shaper()->Select(run.familyKey, !distinct) : 0};
}

std::int16_t FaceSetting::LetterSpacingOf(const epub::SegmentBlock& block, const epub::RunStyle& run,
                                          std::uint16_t step) const noexcept {
  // `part` of `whole`, of `step` pixels, rounded to the nearest pixel, with
  // halves rounded up, as Pixels() rounds a length.
  const auto pixels = [step](std::int64_t part, std::int64_t whole) {
    const std::int64_t halfUp = (2 * part * step) + whole;
    return (halfUp >= 0 ? halfUp : halfUp - ((2 * whole) - 1)) / (2 * whole);
  };
  const auto limit = [&](std::uint16_t thousandths) {
    return thousandths != kNoSpacingLimit ? std::min<std::int64_t>(pixels(thousandths, 1000), INT16_MAX)
                                          : std::int64_t{INT16_MAX};
  };
  // The book's size for the run, in millionths of the reader's size. Text is
  // laid out at the nearest step, which can be much smaller than the size that
  // a book gives its headings, and the spacing is in proportion to the step.
  const std::int64_t wanted = std::max<std::int64_t>(std::int64_t{block.style.size} * run.size, 1);
  return static_cast<std::int16_t>(std::clamp<std::int64_t>(pixels(std::int64_t{run.letterSpacing} * 1000, wanted),
                                                            -limit(choices_.spacing.mostLetterTightening),
                                                            limit(choices_.spacing.mostLetterSpacing)));
}

std::int16_t FaceSetting::RiseOf(const epub::SegmentBlock& block, const epub::RunStyle& run) const noexcept {
  // Blink's amounts (third_party/blink/renderer/core/layout/inline/
  // inline_box_state.cc, InlineLayoutStateStack::ApplyBaselineShift()): a
  // third of the size and a pixel up for `vertical-align: super`, a fifth
  // and a pixel down for `sub`.
  const std::int32_t step = BlockSize(block.style.size);
  std::int32_t rise = 0;
  if ((run.bits & epub::kTextRaised) != 0) {
    rise += ((step + 1) / 3) + 1;
  }
  if ((run.bits & epub::kTextLowered) != 0) {
    rise -= ((step + 2) / 5) + 1;
  }
  return static_cast<std::int16_t>(rise);
}

std::int32_t FaceSetting::Pixels(const epub::StyleLength& length) const noexcept {
  const std::int64_t parts = (std::int64_t{length.em} * size_ * 100) + (std::int64_t{length.px} * size_ * 50) +
                             (std::int64_t{length.percent} * choices_.pageWidth);
  // Rounds to the nearest pixel, with halves rounded up, for negative lengths
  // as for positive ones.
  const std::int64_t halfUp = parts + (kPartsToAPixel / 2);
  return static_cast<std::int32_t>((halfUp >= 0 ? halfUp : halfUp - (kPartsToAPixel - 1)) / kPartsToAPixel);
}

FaceSetting::Sides FaceSetting::SidesOf(const epub::BlockStyle& said, std::int64_t out) const noexcept {
  const std::int64_t page = choices_.pageWidth;
  SideMargins margins{.left = Pixels(said.marginLeft), .right = Pixels(said.marginRight)};
  if (IsCentered(said)) {
    margins = CenteredMargins(margins.left, margins.right, Pixels(said.width), page);
  }
  (said.direction != 0 ? margins.right : margins.left) -= out;
  // The indent moves the first line in from the start side, which leaves its
  // left edge in place in a block read from right to left.
  const BlockSides held =
      HeldSides(margins.left, margins.right, Pixels(said.indent), said.direction != 0, page, choices_.spacing);
  Sides sides;
  sides.restLeft = held.left;
  sides.rest = page - held.left - held.right;
  sides.firstLeft = held.firstLeft;
  sides.first = page - held.firstLeft - held.firstRight;
  if ((said.has & epub::kBlockMarker) != 0 && itemIn_ != 0) {
    // Moves the lines in from the side that the marker stands at: the left, or
    // the right in a block read from right to left. ItemIn() leaves them a
    // tenth of the page's text.
    sides.rest -= itemIn_;
    sides.first -= itemIn_;
    if (said.direction == 0) {
      sides.restLeft += itemIn_;
      sides.firstLeft += itemIn_;
    }
  }
  return sides;
}

std::uint16_t FaceSetting::ItemIn(const epub::SegmentBlock& block) noexcept {
  itemIn_ = 0;
  if ((block.style.has & epub::kBlockMarker) == 0 || choices_.pageMargin == kAnyMargin || stepCount_ == 0) {
    return 0;
  }
  // The setting does not know yet whether the block has a drop cap, which takes
  // the place of the first line's indent. So the markers of a block whose
  // record marks one count from its first line or from its later lines,
  // whichever begin further out.
  const Sides sides = SidesOf(block.style);
  const bool besideCapital = (block.style.breaking & epub::kBreakDropped) != 0 && sides.first < sides.rest;
  std::array<ListMarker, kMostMarkers> markers;
  const std::size_t count = Markers(block, OwnNumber(block), besideCapital, markers);
  // How far the marker that reaches furthest would reach past the room beside
  // the page's text.
  std::int64_t past = 0;
  for (std::size_t i = 0; i < count; ++i) {
    const ListMarker& marker = markers[i];
    past = std::max(past, block.style.direction != 0
                              ? std::int64_t{marker.pen} + marker.advance - choices_.pageWidth - choices_.pageMargin
                              : -std::int64_t{marker.pen} - choices_.pageMargin);
  }
  const std::int64_t most = std::min(sides.rest, sides.first) - (std::int64_t{choices_.pageWidth} / 10);
  return static_cast<std::uint16_t>(std::clamp<std::int64_t>(std::min(past, most), 0, 65535));
}

BlockPlace FaceSetting::PlaceOf(const epub::SegmentBlock& block) const noexcept {
  const epub::BlockStyle& said = block.style;
  const Sides sides = SidesOf(said);
  BlockPlace place;
  place.firstLeft = static_cast<std::uint16_t>(sides.firstLeft);
  place.restLeft = static_cast<std::uint16_t>(sides.restLeft);
  place.firstWidth = static_cast<std::uint16_t>(sides.first);
  place.restWidth = static_cast<std::uint16_t>(sides.rest);
  place.align = AlignOf(block);
  return place;
}

LineAlign FaceSetting::AlignOf(const epub::SegmentBlock& block) const noexcept {
  const epub::BlockStyle& said = block.style;
  const bool fromRight = said.direction != 0;
  const std::uint8_t align = (said.has & epub::kBlockAlign) != 0 ? said.align : kAlignStart;
  LineAlign lines = LineAlign::kLeft;
  switch (align) {
    case kAlignLeft:
      lines = LineAlign::kLeft;
      break;
    case kAlignRight:
      lines = LineAlign::kRight;
      break;
    case kAlignCentre:
      lines = LineAlign::kCentre;
      break;
    case kAlignJustified:
      lines = LineAlign::kJustified;
      break;
    case kAlignEnd:
      lines = fromRight ? LineAlign::kLeft : LineAlign::kRight;
      break;
    default:  // The start side, and any number that is not an alignment.
      lines = fromRight ? LineAlign::kRight : LineAlign::kLeft;
      break;
  }
  // As the reader chose: ragged or justified. A block that is centered, aligned
  // right or aligned to the end side, and a heading, stay as they are.
  const LineAlign start = fromRight ? LineAlign::kRight : LineAlign::kLeft;
  const bool heading = block.kind == std::to_underlying(epub::SegmentBlockKind::kHeading);
  if (choices_.justification == Justification::kRagged && lines == LineAlign::kJustified) {
    lines = start;
  } else if (choices_.justification == Justification::kJustified && lines == start && !heading) {
    lines = LineAlign::kJustified;
  }
  return lines;
}

std::int16_t FaceSetting::Baseline(const epub::SegmentBlock& block, std::uint16_t lineHeight,
                                   std::size_t style) const noexcept {
  const auto pixels = RunSize({family_}, block.style.size, 1000);
  std::int32_t ascent = 0;
  std::int32_t descent = 0;
  if (pixels != 0) {
    const auto metrics = measure_.RunFaces()->Metrics({family_}, pixels);
    if (metrics.height == 0 && fileReading_) {
      const auto emergency = catalog_.Find({{FaceRole::kUi}}, StepFor(block.style.size, 1000));
      ascent = emergency.Ascent();
      descent = emergency.Descent();
    } else {
      ascent = metrics.ascent;
      descent = metrics.descent;
    }
  } else {
    const draw::Face face = style < kMostFaces && numbers_[style].paragraph
                                ? measure_.FaceOf(static_cast<std::uint16_t>(style))
                                : catalog_.Find({family_, 0}, StepFor(block.style.size, 1000));
    if (!face.Valid()) {
      return 0;
    }
    ascent = face.Ascent();
    descent = face.Descent();
  }
  const std::int32_t over = std::int32_t{lineHeight} - (ascent + descent);
  // Half of the excess, rounded down (toward negative) where it is negative.
  const std::int32_t half = over >= 0 ? over / 2 : -((1 - over) / 2);
  return static_cast<std::int16_t>(std::clamp<std::int32_t>(ascent + half, INT16_MIN, INT16_MAX));
}

void FaceSetting::MeasureBlock(const epub::SegmentBlock& block, BlockMeasures& measures) noexcept {
  for (Number& number : numbers_) {
    number.taken = false;
  }
  itemIn_ = ItemIn(block);
  const epub::BlockStyle& said = block.style;
  const Sides sides = SidesOf(said);
  measures.restWidth = static_cast<std::uint16_t>(sides.rest * FaceMeasure::kUnitsToAPixel);
  measures.firstWidth = static_cast<std::uint16_t>(sides.first * FaceMeasure::kUnitsToAPixel);
  measures.left = static_cast<std::uint16_t>(sides.restLeft * FaceMeasure::kUnitsToAPixel);
  // Half the reader's text size between a table's columns, and no column
  // narrower than twice that size.
  measures.columnGap =
      static_cast<std::uint16_t>(std::min<std::int64_t>(size_ / 2, 1000) * FaceMeasure::kUnitsToAPixel);
  measures.narrowestColumn =
      static_cast<std::uint16_t>(std::min<std::int64_t>(std::int64_t{size_} * 2, 1000) * FaceMeasure::kUnitsToAPixel);
  measures.pageWidth = static_cast<std::uint16_t>(choices_.pageWidth * FaceMeasure::kUnitsToAPixel);
  if ((said.has & epub::kBlockTable) != 0) {
    measures.characterWidth = CharacterWidth();
  }

  measures.lineHeight = LineHeightOf(said);
  measures.spaceBefore =
      static_cast<std::uint16_t>(HeldSpace(Pixels(said.spaceBefore), choices_.pageHeight, choices_.spacing));
  measures.spaceAfter =
      static_cast<std::uint16_t>(HeldSpace(Pixels(said.spaceAfter), choices_.pageHeight, choices_.spacing));
  SetHyphenCosts(block, BlockSize(said.size), measures);
}

void FaceSetting::SetHyphenCosts(const epub::SegmentBlock& block, std::uint16_t step,
                                 BlockMeasures& measures) const noexcept {
  const HyphenGaps& gaps = AlignOf(block) == LineAlign::kJustified ? choices_.justifiedHyphens : choices_.raggedHyphens;
  measures.hyphenPenalty = GapCost(gaps.hyphen, step);
  measures.hyphenCosts = {.inARow = GapCost(gaps.inARow, step), .beforeLastLine = GapCost(gaps.beforeLastLine, step)};
}

std::uint16_t ParagraphFace::SizeFor(std::uint16_t body, std::uint16_t scale) const noexcept {
  const auto pixels = (std::uint32_t{body} * scale + 500U) / 1000U;
  return pixels <= std::numeric_limits<std::uint16_t>::max() ? static_cast<std::uint16_t>(pixels) : 0;
}

bool FaceSetting::WantsParagraph(const epub::SegmentBlock& block) const noexcept {
  constexpr std::uint16_t kExcluded = epub::kBlockTable | epub::kBlockMarker;
  constexpr std::uint16_t kSplit = epub::kBreakCarriesOn | epub::kBreakDropped;
  return paragraph_ != nullptr && stepCount_ != 0 && family_.number == 0 &&
         block.kind == std::to_underlying(epub::SegmentBlockKind::kParagraph) &&
         paragraph_->SizeFor(size_, block.style.size) != 0 && !SaysLineHeight(block.style) &&
         (block.style.has & kExcluded) == 0 && (block.style.breaking & kSplit) == 0;
}

bool FaceSetting::MeasureParagraph(const epub::SegmentBlock& block, std::string_view text, std::uint16_t& style,
                                   BlockMeasures& measures) noexcept {
  if (!WantsParagraph(block) || text.empty()) {
    return false;
  }
  const auto pixels = paragraph_->SizeFor(size_, block.style.size);
  const auto face = paragraph_->For(text, pixels);
  if (!face.Held() || face.Style() != 0 || face.Role() != family_.kind || face.Size() != pixels) {
    return false;
  }
  const Which which{.face = {family_, 0}, .size = face.Size()};
  auto number = NumberOf(which, true);
  if (number == kMostFaces) {
    bool full = false;
    number = Give(which, full, &face);
    if (number == kMostFaces) {
      return false;
    }
  }
  style = Take(number);
  measures.lineHeight = Held(face.LineHeight(), 1, 65535);
  SetHyphenCosts(block, face.Size(), measures);
  return true;
}

std::size_t FaceSetting::NumberOf(const Which& which, bool paragraph) const noexcept {
  for (std::size_t i = 0; i < kMostFaces; ++i) {
    if (numbers_[i].has && numbers_[i].paragraph == paragraph && numbers_[i].which == which) {
      return i;
    }
  }
  return kMostFaces;
}

std::size_t FaceSetting::Give(const Which& which, bool& full, const draw::Face* supplied) noexcept {
  // Prefers a number with no face yet to one whose face would be replaced;
  // among numbers with faces, picks the least recently used.
  std::size_t pick = kMostFaces;
  for (std::size_t i = 0; i < kMostFaces; ++i) {
    const Number& number = numbers_[i];
    if (number.taken) {
      continue;
    }
    if (pick == kMostFaces || (numbers_[pick].has && (!number.has || number.used < numbers_[pick].used))) {
      pick = i;
    }
  }
  if (pick == kMostFaces) {
    full = true;
    return kMostFaces;
  }
  draw::Face face;
  draw::Face fallback;
  if (supplied) {
    face = *supplied;
  } else {
    const bool emergency = fileReading_ && which.runSize != 0;
    face = catalog_.Find(emergency ? draw::FaceId{{FaceRole::kUi}} : which.face, which.size);
    if (!face.Valid() || !image_.Hold(face)) {
      return kMostFaces;
    }
    if (!emergency) {
      fallback = catalog_.Find({{FaceRole::kFallback}, 0}, which.size);
    }
    if (fallback.Valid() && !image_.Hold(fallback)) {
      fallback = draw::Face{};
    }
  }
  measure_.SetFace(static_cast<std::uint16_t>(pick), face);
  measure_.SetFallback(static_cast<std::uint16_t>(pick), fallback);
  measure_.SetRunFace(static_cast<std::uint16_t>(pick), which.face, which.runSize, which.familyKey);
  measure_.SetRise(static_cast<std::uint16_t>(pick), which.rise);
  measure_.SetSmallCapitals(static_cast<std::uint16_t>(pick), which.smallCapitals);
  measure_.SetOldstyleFigures(static_cast<std::uint16_t>(pick), which.oldstyleFigures);
  measure_.SetLetterSpacing(static_cast<std::uint16_t>(pick), which.letterSpacing);
  numbers_[pick] = Number{.has = true, .paragraph = supplied != nullptr, .which = which, .taken = false, .used = 0};
  ++facesSet_;
  return pick;
}

FaceSetting::FaceLine FaceSetting::LineIn(draw::FamilyId family, std::uint8_t style, std::uint16_t size) noexcept {
  for (Number& number : numbers_) {
    number.taken = false;
  }
  if (stepCount_ == 0) {
    return {};
  }
  auto step = catalog_.NearestSize({family, style}, size);
  if (step == 0) {
    family = family_;
    step = NearestStep(std::uint64_t{size} * 1000);
  }
  const auto resolved = ResolveFace(catalog_, family_, {family, style}, step);
  if (!resolved) {
    return {};
  }
  const Which which{.face = *resolved, .size = step};
  std::size_t number = NumberOf(which);
  if (number == kMostFaces) {
    bool full = false;
    number = Give(which, full);
  }
  if (number == kMostFaces) {
    // The image cannot hold the face, so the line is in the face of a book's
    // unstyled text, and as high as that face's lines are.
    ++runsNotHeld_;
    number = OwnNumber(epub::SegmentBlock{});
  }
  const auto face = measure_.FaceOf(static_cast<std::uint16_t>(number));
  if (!face.Valid()) {
    return {};
  }
  const std::int32_t over = std::int32_t{face.LineHeight()} - (std::int32_t{face.Ascent()} + face.Descent());
  measure_.SetRunFace(static_cast<std::uint16_t>(number), {}, 0);
  return {.style = Take(number),
          .lineHeight = std::max<std::uint16_t>(face.LineHeight(), 1),
          .baseline = static_cast<std::int16_t>(face.Ascent() + std::max<std::int32_t>(over, 0) / 2)};
}

std::uint16_t FaceSetting::Take(std::size_t number) noexcept {
  ++clock_;
  numbers_[number].taken = true;
  numbers_[number].used = clock_;
  return static_cast<std::uint16_t>(number);
}

std::uint16_t FaceSetting::OwnNumber(const epub::SegmentBlock& block) noexcept {
  const Which own = FaceFor(block, epub::RunStyle{});
  std::size_t number = own.size != 0 ? NumberOf(own) : kMostFaces;
  if (number == kMostFaces && own.size != 0) {
    bool full = false;
    number = Give(own, full);
  }
  if (number != kMostFaces) {
    return Take(number);
  }
  // The face used last, if any number has a face.
  for (std::size_t i = 0; i < kMostFaces; ++i) {
    if (numbers_[i].has && !numbers_[i].paragraph &&
        (number == kMostFaces || numbers_[i].used > numbers_[number].used)) {
      number = i;
    }
  }
  return number != kMostFaces ? Take(number) : 0;
}

void FaceSetting::MeasureRun(const epub::SegmentBlock& block, const epub::RunStyle& run,
                             RunMeasures& measures) noexcept {
  // A heading's words are not broken, and a run's are broken by its
  // language's hyphenator.
  const bool heading = block.kind == std::to_underlying(epub::SegmentBlockKind::kHeading);
  measures.hyphenator = heading ? nullptr : hyphenators_.For(run.language);
  measures.style = 0;
  const Which which = FaceFor(block, run);
  if (which.size == 0) {
    return;
  }
  std::size_t number = NumberOf(which);
  if (number == kMostFaces) {
    bool full = false;
    number = Give(which, full);
    if (number == kMostFaces) {
      if (full) {
        ++runsGivenUp_;
      } else {
        ++runsNotHeld_;
      }
      measures.style = OwnNumber(block);
      return;
    }
  }
  measures.style = Take(number);
}

std::uint16_t FaceSetting::CharacterWidth() noexcept {
  if (characterWidth_ != 0) {
    return characterWidth_;
  }
  // The average advance of the letters most used in English, in the face of a
  // book's unstyled text; half the reader's size where the face has none of
  // them, or where the image cannot hold it.
  constexpr std::string_view kLetters = "etaoinshrdlu";
  draw::Face face = catalog_.Find({family_, 0}, StepFor(1000, 1000));
  if (fileReading_) {
    face = measure_.RunFaces()->ForRun({family_}, size_, kLetters, {}, nullptr);
  }
  const bool held = fileReading_ ? face.Held() : face.Valid() && image_.Hold(face);
  std::uint32_t advances = 0;
  std::uint32_t found = 0;
  draw::Glyph glyph;
  for (const char letter : kLetters) {
    if (held && face.Find(static_cast<std::uint8_t>(letter), glyph) && glyph.index != 0) {
      advances += glyph.advance;
      ++found;
    }
  }
  const std::uint32_t width =
      found != 0 ? (advances + (found / 2)) / found : (std::uint32_t{size_} * FaceMeasure::kUnitsToAPixel) / 2U;
  characterWidth_ = static_cast<std::uint16_t>(std::clamp<std::uint32_t>(width, 1, 65535));
  return characterWidth_;
}

std::uint16_t FaceSetting::LineHeightOf(const epub::BlockStyle& said) const noexcept {
  const auto pixels = RunSize({family_}, said.size, 1000);
  const auto step = pixels != 0 ? pixels : StepFor(said.size, 1000);
  if (!SaysLineHeight(said)) {
    if (pixels != 0) {
      const auto height = measure_.RunFaces()->Metrics({family_}, pixels).height;
      if (height != 0) {
        return height;
      }
      return Held(catalog_.Find({{FaceRole::kUi}}, StepFor(said.size, 1000)).LineHeight(), 1, UINT16_MAX);
    }
    return Held(catalog_.Find({family_, 0}, step).LineHeight(), 1, 65535);
  }
  // A number of thousandths of the step, rounded to the nearest pixel.
  const auto ofStep = [step](std::int64_t thousandths) { return ((std::int64_t{step} * thousandths) + 500) / 1000; };
  const std::int64_t lineHeight =
      said.lineMultiple != 0 ? ofStep(said.lineMultiple) : std::int64_t{Pixels(said.lineHeight)};
  return Held(HeldLineHeight(lineHeight, choices_.spacing, ofStep), 1, 65535);
}

bool FaceSetting::Dropped(const epub::SegmentBlock& block, const Capital& capital, DroppedCapital& dropped) noexcept {
  dropped = DroppedCapital{};
  const std::uint8_t lines = DroppedLines(capital);
  if (lines == 0 || stepCount_ == 0) {
    return false;
  }
  const epub::BlockStyle& said = block.style;
  const std::uint16_t step = BlockSize(said.size);
  const std::uint16_t lineHeight = LineHeightOf(said);
  dropped.lines = lines;
  dropped.below = (std::int32_t{lines} - 1) * lineHeight;
  const std::int64_t across = capital.picture ? DropPicture(*capital.picture, step, dropped)
                                              : DropLetters(block, capital, step, lineHeight, dropped);
  // The lines beside it are narrower by the capital and a third of the step,
  // and no narrower than a tenth of the page's text.
  const std::int64_t width = across + ((std::int64_t{step} + 1) / 3);
  if (across <= 0 || SidesOf(said).rest < (std::int64_t{choices_.pageWidth} / 10) + width) {
    dropped = DroppedCapital{};
    return false;
  }
  dropped.across = static_cast<std::uint16_t>(across);
  dropped.width = static_cast<std::uint16_t>(width);
  return true;
}

std::uint32_t FaceSetting::FileCapHeight(std::uint16_t step) noexcept {
  if (step != capStep_) {
    FileCapital body{.face = {family_}};
    CapitalJob job{CapitalJob::Action::kHeight, body, std::uint32_t{step} * 64U, {}, {}};
    if (!measure_.RunFaces()->CapitalWork(job)) {
      return 0;
    }
    capStep_ = step;
    capHeight_ = job.height;
  }
  return capHeight_;
}

std::int64_t FaceSetting::DropLetters(const epub::SegmentBlock& block, const Capital& capital, std::uint16_t step,
                                      std::uint16_t lineHeight, DroppedCapital& dropped) noexcept {
  const Which which = FaceFor(block, capital.run);
  std::size_t glyphs = 0;
  draw::OutlineFace face;
  draw::Fixed size = 0;
  if (fileReading_) {
    auto& run = dropped.file;
    const auto height = FileCapHeight(step);
    if (height == 0) {
      return 0;
    }
    run.face = which.face;
    CapitalJob job{CapitalJob::Action::kMeasure,
                   run,
                   height + static_cast<std::uint32_t>(dropped.below) * 64U,
                   capital.letters,
                   {}};
    auto* shaper = measure_.Shaper();
    // An explicitly styled initial can name a publisher face even
    // when the rest of the paragraph uses the reader's body family.
    if (!(shaper && shaper->CapitalWork(job, capital.run.familyKey)) && !measure_.RunFaces()->CapitalWork(job)) {
      return 0;
    }
    size = static_cast<draw::Fixed>(run.pixels) * draw::kFixedOne;
    glyphs = run.count;
  } else {
    face = catalog_.NearestOutlines(which.face);
    if (!face.Valid() || !image_.Hold(face)) {
      return 0;
    }
    // Its characters' glyphs, each of which must have an outline.
    std::string_view rest = capital.letters;
    while (!rest.empty()) {
      std::uint32_t codePoint = 0;
      if (glyphs == kMostDroppedGlyphs || !TakeCharacter(rest, codePoint) ||
          !face.Find(codePoint, dropped.glyph[glyphs])) {
        return 0;
      }
      ++glyphs;
    }

    // As tall as all but one of the lines it stands beside, plus the text's
    // capitals: those of the regular outline face of the reader's family at the
    // block's step, or of the letter's own face where there is none.
    draw::OutlineFace text = catalog_.FindOutlines({family_, 0});
    if (!text.Valid() || !image_.Hold(text)) {
      text = face;
    }
    const std::uint64_t height =
        (static_cast<std::uint64_t>(dropped.below) * 64U) +
        draw::LetterPainter::CapitalsAt(text, static_cast<draw::Fixed>(step) * draw::kFixedOne);
    size = draw::LetterPainter::SizeForCapitals(face,
                                                static_cast<std::uint32_t>(std::min<std::uint64_t>(height, 1U << 30U)));
    if (size <= 0) {
      return 0;
    }
  }

  // Its ink, measured from where it begins, with each glyph a whole number of
  // pixels after the one before, by the previous glyph's advance.
  std::int64_t pen = 0;
  std::int64_t right = 0;
  std::int64_t deepest = 0;  // How far its ink reaches below its baseline.
  for (std::size_t i = 0; i < glyphs; ++i) {
    draw::LetterMeasures measures{};
    if (fileReading_) {
      measures = dropped.file.letters[i].ink;
    } else {
      const auto measured = draw::LetterPainter::Measure(dropped.glyph[i], face.Units(), size);
      if (!measured) {
        return 0;
      }
      measures = *measured;
    }
    if (i == 0) {
      pen = measures.width != 0 ? -std::int64_t{measures.left} : 0;
    }
    dropped.pen[i] = static_cast<std::int16_t>(std::clamp<std::int64_t>(pen, INT16_MIN, INT16_MAX));
    if (measures.width != 0) {
      right = std::max(right, pen + measures.left + measures.width);
      deepest = std::max(deepest, std::int64_t{measures.height} - measures.top);
    }
    pen += (std::int64_t{measures.advance} + 2) / 4;
  }
  // The capital stands on the baseline of the last of the lines that its
  // size calls for. The next line's text begins below that baseline by the
  // line height less the text face's ascent, which is where Baseline() puts
  // it. The room is never less than the face's descent, which the text's
  // own descenders reach. The ink of a capital with a tail, such as a Q or
  // a J, reaches further. One more line then stands beside the capital for
  // each line that the ink reaches into, so that no text is laid out over
  // the tail.
  const draw::Face ofText = catalog_.Find({family_, 0}, step);
  const auto metrics = fileReading_ ? measure_.RunFaces()->Metrics({family_}, step) : draw::LineMetrics{};
  const std::int64_t room =
      metrics.height != 0 ? std::max<std::int64_t>({std::int64_t{lineHeight} - metrics.ascent, metrics.descent, 0})
      : ofText.Valid()    ? std::max<std::int64_t>({std::int64_t{lineHeight} - ofText.Ascent(), ofText.Descent(), 0})
                          : std::int64_t{lineHeight};
  const std::int64_t more = deepest > room ? (deepest - room + lineHeight - 1) / lineHeight : 0;
  dropped.lines = static_cast<std::uint8_t>(std::min<std::int64_t>(dropped.lines + more, UINT8_MAX));
  dropped.face = face;
  dropped.size = size;
  dropped.glyphs = static_cast<std::uint8_t>(glyphs);
  return right;
}

bool FaceSetting::PaintCapital(FileCapital& capital, std::span<std::uint8_t> picture) noexcept {
  CapitalJob job{.action = CapitalJob::Action::kPaint, .capital = capital, .text = {}, .picture = picture};
  if (capital.external != 0) {
    auto* shaper = measure_.Shaper();
    return shaper != nullptr && shaper->CapitalWork(job, 0);
  }
  return measure_.RunFaces() != nullptr && measure_.RunFaces()->CapitalWork(job);
}

std::int64_t FaceSetting::DropPicture(const DeclaredPicture& picture, std::uint16_t step,
                                      DroppedCapital& dropped) noexcept {
  // Dropped() calls this only for a picture whose size the chapter records,
  // which DroppedLines() requires; the check keeps WidthAt() from dividing by
  // 0 for any other.
  const PictureShape shape = PictureShape::Of(picture.file);
  const draw::Face ofText = catalog_.Find({family_, 0}, step);
  const auto metrics = fileReading_ ? measure_.RunFaces()->Metrics({family_}, step) : draw::LineMetrics{};
  if (!shape.Known() || (!ofText.Valid() && metrics.height == 0)) {
    return 0;
  }
  // Match the height of a dropped letter, falling back to text ascent.
  std::int64_t capitals = 0;
  if (fileReading_) {
    capitals = (FileCapHeight(step) + 32U) / 64U;
  } else if (const auto outlines = catalog_.FindOutlines({family_, 0}); outlines.Valid()) {
    capitals =
        (std::int64_t{draw::LetterPainter::CapitalsAt(outlines, static_cast<draw::Fixed>(step) * draw::kFixedOne)} +
         32) /
        64;
  }
  if (capitals <= 0) {
    capitals = std::max<std::int64_t>(metrics.height != 0 ? metrics.ascent : ofText.Ascent(), 1);
  }
  const std::int64_t down = dropped.below + capitals;
  if (down > UINT16_MAX) {
    return 0;
  }
  dropped.down = static_cast<std::uint16_t>(down);
  return shape.WidthAt(down);
}

void FaceSetting::MeasureDropped(const epub::SegmentBlock& block, const Capital& capital,
                                 DroppedMeasures& measures) noexcept {
  measures = DroppedMeasures{};
  DroppedCapital dropped;
  if (Dropped(block, capital, dropped)) {
    measures.lines = dropped.lines;
    measures.width = static_cast<std::uint16_t>(
        std::min<std::uint32_t>(std::uint32_t{dropped.width} * FaceMeasure::kUnitsToAPixel, 65535));
  }
}

std::size_t FaceSetting::Markers(const epub::SegmentBlock& block, std::uint16_t style, bool besideCapital,
                                 std::span<ListMarker, kMostMarkers> markers) noexcept {
  const epub::BlockStyle& said = block.style;
  if ((said.has & epub::kBlockMarker) == 0 || stepCount_ == 0) {
    return 0;
  }
  const bool fromRight = said.direction != 0;
  const std::int32_t space = measure_.SpaceWidth(style) / FaceMeasure::kUnitsToAPixel;
  const BlockPlace place = PlaceOf(block);
  // The side that the next marker stands a space beyond: the start of the
  // first line, or of the drop cap that stands where the later lines begin, and
  // then the start of the last marker placed.
  const std::int32_t left = besideCapital ? place.restLeft : place.firstLeft;
  const std::int32_t width = besideCapital ? place.restWidth : place.firstWidth;
  std::int32_t side = fromRight ? left + width : left;
  const std::size_t outer = std::min<std::size_t>(said.outerMarkers, epub::kMostOuterMarkers);
  std::size_t count = 0;
  for (std::size_t which = 0; which <= outer; ++which) {
    ListMarker& marker = markers[count];
    const bool own = which == 0;
    if (!Shape(own ? said.marker : said.outer[which - 1].marker, own ? said.markerNumber : said.outer[which - 1].number,
               style, marker)) {
      continue;
    }
    if (!own) {
      // The item's start side, with the item's margin held as the block's
      // margins are; or the start of the marker inside it, if that is
      // further out.
      const Sides item = SidesOf(said, Pixels(said.outer[which - 1].offset));
      side = fromRight ? std::max<std::int32_t>(side, static_cast<std::int32_t>(item.restLeft + item.rest))
                       : std::min<std::int32_t>(side, static_cast<std::int32_t>(item.restLeft));
    }
    marker.pen = fromRight ? side + space : side - space - marker.advance;
    side = fromRight ? marker.pen + marker.advance : marker.pen;
    ++count;
  }
  return count;
}

bool FaceSetting::Shape(std::uint8_t kind, std::uint32_t number, std::uint16_t style, ListMarker& marker) noexcept {
  marker = ListMarker{};
  const std::string_view text = MarkerText(kind, number, marker.bytes);
  if (text.empty()) {
    return false;
  }
  marker.size = static_cast<std::uint8_t>(text.size());
  marker.style = style;
  const auto which = static_cast<epub::StyleMarker>(kind);
  const std::uint32_t symbol = which == epub::StyleMarker::kDisc     ? 0x2022U
                               : which == epub::StyleMarker::kCircle ? 0x25E6U
                               : which == epub::StyleMarker::kSquare ? 0x25AAU
                                                                     : 0U;
  // Whether the block's own face has a glyph for a character, which is never
  // glyph 0, the face's glyph for a missing character. The setting does not
  // consult the fallback face: it draws a shape that the face has no glyph for
  // in the box of the face's bullet, so the shape has the size that its text
  // calls for, where a fallback's glyph would have the size that another font
  // gave it.
  const auto has = [](draw::Face face, std::uint32_t codePoint, draw::Glyph& glyph) {
    return face.Find(codePoint, glyph) && glyph.index != 0 && glyph.width != 0;
  };
  draw::Glyph own;
  if (symbol == 0 || has(measure_.ForText(style, text).FaceOf(style), symbol, own)) {
    const std::array<std::uint8_t, 1> ends{marker.size};
    std::array<std::uint16_t, 1> widths{};
    std::array<std::uint16_t, 1> hyphens{};
    measure_.Measure(text, style, ends, widths, hyphens);
    marker.advance = static_cast<std::uint16_t>(widths[0] / FaceMeasure::kUnitsToAPixel);
  } else {
    marker.picture = true;
    marker.shape = which == epub::StyleMarker::kCircle   ? draw::MarkerShape::kCircle
                   : which == epub::StyleMarker::kSquare ? draw::MarkerShape::kSquare
                                                         : draw::MarkerShape::kDisc;
    // A run selection borrows only its own glyphs. Request the bullet
    // separately after the failed lookup, before using its dimensions.
    const auto face = measure_.ForText(style, "•").FaceOf(style);
    draw::Glyph bullet;
    if (has(face, 0x2022, bullet)) {
      marker.width = bullet.width;
      marker.height = bullet.height;
      marker.left = bullet.left;
      marker.top = bullet.top;
      marker.advance = FaceMeasure::PenStep(bullet);
    } else {
      const std::int32_t xHeight = face.XHeight();
      const std::int32_t across = std::clamp<std::int32_t>((xHeight / 2) + 1, 2, 255);
      const std::int32_t side = (across + 2) / 4;
      marker.width = static_cast<std::uint8_t>(across);
      marker.height = static_cast<std::uint8_t>(across);
      marker.left = static_cast<std::int8_t>(side);
      marker.top = static_cast<std::int8_t>(std::min<std::int32_t>(((xHeight + across) + 1) / 2, INT8_MAX));
      marker.advance = static_cast<std::uint16_t>(across + (2 * side));
    }
    if (marker.shape == draw::MarkerShape::kSquare) {
      // Seven eighths of the box, in its middle.
      const auto across = std::max<std::int32_t>(((std::min(marker.width, marker.height) * 7) + 4) / 8, 1);
      marker.left = static_cast<std::int8_t>(
          std::clamp<std::int32_t>(marker.left + ((marker.width - across) / 2), INT8_MIN, INT8_MAX));
      marker.top = static_cast<std::int8_t>(
          std::clamp<std::int32_t>(marker.top - ((marker.height - across) / 2), INT8_MIN, INT8_MAX));
      marker.width = static_cast<std::uint8_t>(across);
      marker.height = static_cast<std::uint8_t>(across);
    }
  }
  return true;
}

draw::FaceLines FaceSetting::Lines(std::uint16_t style) const noexcept {
  const draw::Face face = measure_.FaceOf(style);
  if (!face.Valid()) {
    return {};
  }
  const auto pixels = style < kMostFaces ? numbers_[style].which.runSize : 0;
  const std::int32_t size = pixels != 0 ? pixels : face.Size();
  draw::FaceLines given;
  if (pixels != 0) {
    given = measure_.RunFaces()->Metrics(numbers_[style].which.face, static_cast<std::uint16_t>(pixels)).lines;
  } else if (style >= kMostFaces || !numbers_[style].paragraph) {
    given = image_.Lines(face);
  }
  // A CSS pixel: a sixteenth of the size, rounded to the nearest pixel, with
  // halves rounded up.
  const std::int32_t cssPixel = (size + 8) / 16;
  const std::int32_t thickest = std::max<std::int32_t>(size / 4, 1);
  const auto thickness = [&](std::uint16_t said) {
    return static_cast<std::uint16_t>(std::clamp<std::int32_t>(said != 0 ? said : cssPixel, 1, thickest));
  };
  const auto top = [&](std::int32_t said) { return static_cast<std::int16_t>(std::clamp(said, -size, size)); };
  return {.underline = top(given.underlineThickness != 0 ? given.underline : -((size + 5) / 10)),
          .underlineThickness = thickness(given.underlineThickness),
          .strikeout = top(given.strikeoutThickness != 0 ? given.strikeout : ((face.XHeight() * 3) + 2) / 5),
          .strikeoutThickness = thickness(given.strikeoutThickness)};
}

bool FaceSetting::Rule(const epub::SegmentBlock& block, std::uint16_t lineHeight, std::uint16_t left,
                       std::uint16_t room, RuleLine& rule) const noexcept {
  rule = {};
  if (block.kind != std::to_underlying(epub::SegmentBlockKind::kRule) ||
      (block.style.breaking & epub::kBreakRuleLine) == 0) {
    return false;
  }
  // Between the block's sides, with no first-line indent, since a rule has no
  // text to lay out. In a row of a table, between its cell's sides.
  const BlockPlace place = PlaceOf(block);
  const std::int32_t from = room != 0 ? left / FaceMeasure::kUnitsToAPixel : place.restLeft;
  const std::int32_t across = room != 0 ? room / FaceMeasure::kUnitsToAPixel : place.restWidth;
  const std::int32_t width =
      IsCentered(block.style) ? std::min<std::int32_t>(Pixels(block.style.width), across) : across / 4;
  if (width <= 0) {
    return false;
  }
  // A CSS pixel, which is a sixteenth of the reader's size.
  constexpr epub::StyleLength kCssPixel{.em = 0, .px = 8, .percent = 0};
  const std::int32_t thickness = std::clamp<std::int32_t>(Pixels(kCssPixel), 1, UINT8_MAX);
  rule.left = static_cast<std::uint16_t>(from + ((across - width) / 2));
  rule.width = static_cast<std::uint16_t>(width);
  rule.thickness = static_cast<std::uint8_t>(thickness);
  rule.top = static_cast<std::uint16_t>(std::max<std::int32_t>(std::int32_t{lineHeight} - thickness, 0) / 2);
  return true;
}

std::int32_t BlockPlace::CellIndent(bool first) const noexcept {
  return first ? std::max<std::int32_t>(restWidth - firstWidth, 0) : 0;
}

std::int32_t BlockPlace::CellRoom(std::uint16_t room, bool first) const noexcept {
  return std::max<std::int32_t>((room / FaceMeasure::kUnitsToAPixel) - CellIndent(first), 1);
}

PictureMeasures FaceSetting::MeasurePicture(const epub::SegmentBlock& block, const DeclaredPicture& picture) noexcept {
  // Fit the line the drawer will use. The indent affects only the first
  // line, while a percentage width always refers to the containing block.
  const BlockPlace place = PlaceOf(block);
  const std::int64_t room = std::max<std::int64_t>(picture.firstLine ? place.firstWidth : place.restWidth, 1);
  // A length in CSS pixels counts as that many of the panel's pixels, as the
  // picture's own pixels do, so that a picture that the book declares at its
  // own size is as high as one that declares nothing. A length that is not
  // positive declares nothing.
  const auto pixels = [&](const epub::StyleLength& length, std::int64_t whole) {
    const std::int64_t parts = (std::int64_t{length.em} * size_ * 100) + (std::int64_t{length.px} * 800) +
                               (std::int64_t{length.percent} * whole);
    return std::max<std::int64_t>((parts + (kPartsToAPixel / 2)) / kPartsToAPixel, 0);
  };
  const std::int64_t declaredWidth = pixels(picture.width, place.restWidth);
  // A percentage of the height counts for nothing, as in CSS, where the block
  // that holds the picture has no height of its own.
  const std::int64_t declaredHeight = pixels(picture.height, 0);
  std::int64_t lineHeight = declaredHeight > 0 ? declaredHeight : kUnknownPicture;
  const PictureShape shape = PictureShape::Of(picture.file);
  if (shape.Known()) {
    // As high as the book declares it, or as its declared width makes it,
    // keeping its shape; within both where the book declares both; and as
    // high as its own pixels where the book declares neither.
    lineHeight = shape.HeightAsDeclared(declaredWidth, declaredHeight);
    // Scaled down to the width of the block's first line where it is wider,
    // and rounded down, so that it is never wider than the line.
    if (lineHeight * shape.across > room * shape.down) {
      lineHeight = (room * shape.down) / shape.across;
    }
  }
  const std::uint16_t height = Held(std::min<std::int64_t>(lineHeight, choices_.pageHeight), 1, 65535);
  // Compare the width drawn at the final height, including rounding to whole pixels.
  const bool wide = picture.cellRoom != 0 && shape.Known() &&
                    std::min(shape.WidthAt(height), room) > place.CellRoom(picture.cellRoom, picture.firstLine);
  return {.height = height, .widerThanCell = wide};
}

InlinePicture FaceSetting::MeasureInline(const epub::SegmentBlock& block, const DeclaredPicture& picture,
                                         std::uint16_t style) noexcept {
  const BookPicture shown = BookPictureSize(picture);
  if (shown.height == 0) {
    return {};
  }
  // As large beside the text around it as the book shows it beside a text of
  // a book's usual 16 pixels: a CSS pixel is a sixteenth of that text's size.
  const std::int64_t size = style < kMostFaces && numbers_[style].has ? numbers_[style].which.Pixels() : size_;
  const std::int64_t height = ((std::int64_t{shown.height} * size) + (kBookTextPixels / 2)) / kBookTextPixels;
  // The setter measures the picture before choosing its line. It must fit
  // even on the narrowest line, where a drop cap replaces the indent.
  const BlockPlace place = PlaceOf(block);
  std::int64_t room = std::min(place.firstWidth, place.restWidth);
  if (picture.besideRoom != 0) {
    room = picture.besideRoom / FaceMeasure::kUnitsToAPixel;
  } else if (picture.cellRoom != 0) {
    room = place.CellRoom(picture.cellRoom, true);
  }
  const std::uint16_t lineHeight = LineHeightOf(block.style);
  return FitInline(PictureShape::Of(picture.file), height, lineHeight, Baseline(block, lineHeight), room,
                   FaceMeasure::kUnitsToAPixel);
}

}  // namespace bn::layout
