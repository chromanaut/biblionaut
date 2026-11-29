#include "layout/face_setting.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>

#include "epub/css.h"
#include "epub/style_values.h"

namespace bn::layout {

namespace {

using draw::FaceRole;
using epub::CssFamilyClass;

// A bundle counts a book's text by the classes a style sheet's families
// come to.
static_assert(epub::kBundleClasses == epub::kCssFamilyClasses);

// A length is added up in parts of a pixel this small, so that each of its
// three amounts is whole.
constexpr std::int64_t kPartsToAPixel = 6400;

// The numbers a block's record has for how its lines stand.
constexpr std::uint8_t kAlignLeft = epub::AlignNumber(epub::StyleAlign::kLeft);
constexpr std::uint8_t kAlignRight = epub::AlignNumber(epub::StyleAlign::kRight);
constexpr std::uint8_t kAlignCentre = epub::AlignNumber(epub::StyleAlign::kCenter);
constexpr std::uint8_t kAlignJustified = epub::AlignNumber(epub::StyleAlign::kJustify);
constexpr std::uint8_t kAlignStart = epub::AlignNumber(epub::StyleAlign::kStart);
constexpr std::uint8_t kAlignEnd = epub::AlignNumber(epub::StyleAlign::kEnd);

constexpr FaceRole Other(FaceRole kind) noexcept {
  return kind == FaceRole::kSans ? FaceRole::kSerif : FaceRole::kSans;
}

std::uint16_t Held(std::int64_t value, std::int64_t least, std::int64_t most) noexcept {
  return static_cast<std::uint16_t>(std::clamp<std::int64_t>(value, least, most));
}

std::size_t ClassNumber(CssFamilyClass familyClass) noexcept { return static_cast<std::size_t>(familyClass); }

}  // namespace

const char* BodyClassName(BodyClass body) noexcept {
  switch (body) {
    case BodyClass::kUndetermined:
      return "undetermined";
    case BodyClass::kSerif:
      return "serif";
    case BodyClass::kSans:
      return "sans";
  }
  return "undetermined";
}

BodyClass BodyClassOf(const epub::BundleTotals& totals) noexcept {
  if (totals.notImported != 0) {
    return BodyClass::kUndetermined;
  }
  const std::uint64_t unset = totals.classCharacters[ClassNumber(CssFamilyClass::kUnset)];
  const std::uint64_t serif = totals.classCharacters[ClassNumber(CssFamilyClass::kSerif)];
  const std::uint64_t sans = totals.classCharacters[ClassNumber(CssFamilyClass::kSans)];
  // Each count is of a book's characters, so two of them do not come to
  // more than 64 bits hold.
  return sans > unset + serif ? BodyClass::kSans : BodyClass::kSerif;
}

FaceSetting::FaceSetting(draw::FontImage& image, FaceMeasure& measure) noexcept : image_(image), measure_(measure) {}

bool FaceSetting::Choose(const ReadingChoices& choices) noexcept {
  choices_ = choices;
  if (choices_.kind != FaceRole::kSans) {
    choices_.kind = FaceRole::kSerif;
  }
  choices_.pageWidth = std::min<std::uint16_t>(choices_.pageWidth, FaceMeasure::kMostPixels);
  Forget();

  // The smallest sizes the image has a regular face of the kind at: each
  // time through, the smallest that is larger than the last kept.
  stepCount_ = 0;
  size_ = 0;
  std::uint16_t above = 0;
  while (stepCount_ < kMostSteps) {
    std::uint16_t next = 0;
    for (std::size_t i = 0; i < image_.Faces(); ++i) {
      const draw::Face face = image_.FaceAt(i);
      if (face.Valid() && face.Role() == choices_.kind && face.Style() == 0 && face.Size() > above &&
          (next == 0 || face.Size() < next)) {
        next = face.Size();
      }
    }
    if (next == 0) {
      break;
    }
    steps_[stepCount_] = next;
    ++stepCount_;
    above = next;
  }
  if (stepCount_ == 0) {
    return false;
  }
  size_ = NearestStep(std::uint64_t{choices.size} * 1000U);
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
  // The steps are in order, so the first that is as near as any is the
  // smallest such.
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

FaceSetting::Which FaceSetting::FaceFor(const epub::SegmentBlock& block, const epub::RunStyle& run) const noexcept {
  if (stepCount_ == 0) {
    return Which{};
  }
  const FaceRole reader = choices_.kind;
  bool italic = (run.bits & epub::kTextItalic) != 0;
  FaceRole kind = reader;
  if (run.familyClass == ClassNumber(CssFamilyClass::kMono)) {
    kind = FaceRole::kMono;
  } else if (run.familyClass == ClassNumber(CssFamilyClass::kScript)) {
    italic = !italic;
  } else if (choices_.body != BodyClass::kUndetermined && run.familyClass <= ClassNumber(CssFamilyClass::kSans)) {
    // Unset, serif or sans: text that names no face is as serif text is.
    const FaceRole named = run.familyClass == ClassNumber(CssFamilyClass::kSans) ? FaceRole::kSans : FaceRole::kSerif;
    const FaceRole body = choices_.body == BodyClass::kSans ? FaceRole::kSans : FaceRole::kSerif;
    kind = body == reader ? named : Other(named);
  }
  const std::uint8_t style =
      static_cast<std::uint8_t>(((run.bits & epub::kTextBold) != 0 ? draw::kBold : 0U) | (italic ? draw::kItalic : 0U));
  const std::uint16_t size = StepFor(block.style.size, run.size);
  draw::Face face = image_.Nearest(kind, style, size);
  if (!face.Valid()) {
    face = image_.Nearest(reader, style, size);
  }
  if (!face.Valid()) {
    return Which{};
  }
  return {.kind = face.Role(), .style = face.Style(), .size = face.Size()};
}

std::int32_t FaceSetting::Pixels(const epub::StyleLength& length) const noexcept {
  const std::int64_t parts = (std::int64_t{length.em} * size_ * 100) + (std::int64_t{length.px} * size_ * 50) +
                             (std::int64_t{length.percent} * choices_.pageWidth);
  // To the nearest pixel, a half going up, below nothing as above it.
  const std::int64_t halfUp = parts + (kPartsToAPixel / 2);
  return static_cast<std::int32_t>((halfUp >= 0 ? halfUp : halfUp - (kPartsToAPixel - 1)) / kPartsToAPixel);
}

FaceSetting::Sides FaceSetting::SidesOf(const epub::BlockStyle& said) const noexcept {
  const std::int64_t page = choices_.pageWidth;
  const std::int64_t narrowest = page / 10;
  const std::int64_t indent = Pixels(said.indent);
  Sides sides;
  sides.rest = std::clamp<std::int64_t>(page - Pixels(said.marginLeft) - Pixels(said.marginRight), narrowest, page);
  sides.first = std::clamp<std::int64_t>(sides.rest - indent, narrowest, page);
  sides.restLeft = std::clamp<std::int64_t>(Pixels(said.marginLeft), 0, page - sides.rest);
  // The first line is moved in from the side lines start at, which leaves
  // its left where it was in a block read from right to left.
  const std::int64_t firstLeft = said.direction != 0 ? sides.restLeft : sides.restLeft + indent;
  sides.firstLeft = std::clamp<std::int64_t>(firstLeft, 0, page - sides.first);
  return sides;
}

BlockPlace FaceSetting::PlaceOf(const epub::SegmentBlock& block) const noexcept {
  const epub::BlockStyle& said = block.style;
  const Sides sides = SidesOf(said);
  BlockPlace place;
  place.firstLeft = static_cast<std::uint16_t>(sides.firstLeft);
  place.restLeft = static_cast<std::uint16_t>(sides.restLeft);
  place.firstWidth = static_cast<std::uint16_t>(sides.first);
  place.restWidth = static_cast<std::uint16_t>(sides.rest);
  const bool fromRight = said.direction != 0;
  const std::uint8_t align = (said.has & epub::kBlockAlign) != 0 ? said.align : kAlignStart;
  switch (align) {
    case kAlignLeft:
      place.align = LineAlign::kLeft;
      break;
    case kAlignRight:
      place.align = LineAlign::kRight;
      break;
    case kAlignCentre:
      place.align = LineAlign::kCentre;
      break;
    case kAlignJustified:
      place.align = LineAlign::kJustified;
      break;
    case kAlignEnd:
      place.align = fromRight ? LineAlign::kLeft : LineAlign::kRight;
      break;
    default:  // The side lines start from, and any number that is none.
      place.align = fromRight ? LineAlign::kRight : LineAlign::kLeft;
      break;
  }
  return place;
}

std::int16_t FaceSetting::Baseline(const epub::SegmentBlock& block, std::uint16_t lineHeight) const noexcept {
  const draw::Face face = image_.Nearest(choices_.kind, 0, StepFor(block.style.size, 1000));
  if (!face.Valid()) {
    return 0;
  }
  const std::int32_t ascent = face.Ascent();
  const std::int32_t over = std::int32_t{lineHeight} - (ascent + face.Descent());
  // Half of what is over, going down where there is less than nothing.
  const std::int32_t half = over >= 0 ? over / 2 : -((1 - over) / 2);
  return static_cast<std::int16_t>(std::clamp<std::int32_t>(ascent + half, INT16_MIN, INT16_MAX));
}

void FaceSetting::MeasureBlock(const epub::SegmentBlock& block, BlockMeasures& measures) noexcept {
  for (Number& number : numbers_) {
    number.taken = false;
  }
  const epub::BlockStyle& said = block.style;
  const Sides sides = SidesOf(said);
  measures.restWidth = static_cast<std::uint16_t>(sides.rest * FaceMeasure::kUnitsToAPixel);
  measures.firstWidth = static_cast<std::uint16_t>(sides.first * FaceMeasure::kUnitsToAPixel);

  const std::uint16_t step = StepFor(said.size, 1000);
  std::int64_t lineHeight = 0;
  if ((said.has & epub::kBlockLineHeight) == 0) {
    lineHeight = image_.Nearest(choices_.kind, 0, step).LineHeight();
  } else if (said.lineMultiple != 0) {
    lineHeight = ((std::int64_t{step} * said.lineMultiple) + 500) / 1000;
  } else {
    lineHeight = Pixels(said.lineHeight);
  }
  measures.lineHeight = Held(lineHeight, 1, 65535);
  measures.spaceBefore = Held(Pixels(said.spaceBefore), 0, 65535);
  measures.spaceAfter = Held(Pixels(said.spaceAfter), 0, 65535);
  measures.hyphenPenalty = kHyphenPenalty;
}

std::size_t FaceSetting::NumberOf(const Which& which) const noexcept {
  for (std::size_t i = 0; i < kMostFaces; ++i) {
    if (numbers_[i].has && numbers_[i].which == which) {
      return i;
    }
  }
  return kMostFaces;
}

std::size_t FaceSetting::Give(const Which& which, bool& full) noexcept {
  // A number with no face yet, before one whose face would be given up; and
  // of those with faces, the one used least lately.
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
  draw::Face face = image_.Find(which.kind, which.style, which.size);
  if (!face.Valid() || !image_.Hold(face)) {
    return kMostFaces;
  }
  draw::Face fallback = image_.Find(FaceRole::kFallback, 0, which.size);
  if (fallback.Valid() && !image_.Hold(fallback)) {
    fallback = draw::Face{};
  }
  measure_.SetFace(static_cast<std::uint16_t>(pick), face);
  measure_.SetFallback(static_cast<std::uint16_t>(pick), fallback);
  numbers_[pick] = Number{.has = true, .which = which, .taken = false, .used = 0};
  ++facesSet_;
  return pick;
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
  // Whatever face was used last, if any number has a face.
  for (std::size_t i = 0; i < kMostFaces; ++i) {
    if (numbers_[i].has && (number == kMostFaces || numbers_[i].used > numbers_[number].used)) {
      number = i;
    }
  }
  return number != kMostFaces ? Take(number) : 0;
}

void FaceSetting::MeasureRun(const epub::SegmentBlock& block, const epub::RunStyle& run,
                             RunMeasures& measures) noexcept {
  measures.hyphenator = choices_.hyphenator;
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

void FaceSetting::MeasureDropped(const epub::SegmentBlock& /*block*/, const epub::RunStyle& /*run*/,
                                 std::string_view /*capital*/, DroppedMeasures& measures) noexcept {
  // Beside no line: in its own, with the rest of the block's text.
  measures = DroppedMeasures{};
}

std::uint16_t FaceSetting::PictureHeight(const epub::SegmentBlock& /*block*/, const epub::StyleLength& /*width*/,
                                         const epub::StyleLength& height,
                                         const epub::SegmentPicture* picture) noexcept {
  const std::int64_t page = choices_.pageWidth;
  std::int64_t lineHeight = Pixels(height);
  lineHeight = lineHeight > 0 ? lineHeight : kUnknownPicture;
  if (picture != nullptr && picture->sized && picture->width != 0 && picture->height != 0) {
    lineHeight =
        picture->width > page ? (std::int64_t{picture->height} * page) / picture->width : std::int64_t{picture->height};
  }
  return Held(std::min<std::int64_t>(lineHeight, choices_.pageHeight), 1, 65535);
}

}  // namespace bn::layout
