#include "layout/mark_placer.h"

#include <algorithm>

#include "unicode/composition.h"

namespace bn::layout {

namespace {

// Unicode's canonical combining classes of the marks that go on a letter.
constexpr std::uint8_t kThrough = 1;
constexpr std::uint8_t kJoinedBelow = 202;  // A cedilla and an ogonek, among others.
constexpr std::uint8_t kBelow = 220;
constexpr std::uint8_t kAbove = 230;
constexpr std::uint8_t kBelowTwo = 233;  // Below its letter and the next one.
constexpr std::uint8_t kAboveTwo = 234;
constexpr std::uint8_t kIotaSubscript = 240;

// The number of rows in which an italic stroke moves one pixel to the right.
// The strokes of Noto's italics lean 12 degrees, which is a pixel in 4.7 rows.
constexpr std::int32_t kItalicRowsToAPixel = 5;

}  // namespace

void MarkPlacer::Begin(const Ink& letter, std::int32_t letters) noexcept {
  // Each letter of a ligature has an equal share of its columns, so the middle
  // of the last letter is half a share before the right edge.
  middle_ = (2 * (letter.left + letter.width)) - (letter.width / std::max<std::int32_t>(letters, 1));
  middleRow_ = (2 * letter.top) - letter.height;
  top_ = letter.top;
  bottom_ = letter.top - letter.height;
  hasLetter_ = true;
}

MarkPlacer::Move MarkPlacer::Add(std::uint32_t character, const Ink& mark, const Font& font) noexcept {
  Move move;
  if (!hasLetter_) {
    return move;
  }
  const std::uint8_t place = unicode::CombiningClass(character);
  const bool above = place == kAbove || place == kAboveTwo;
  const bool below = place == kBelow || place == kJoinedBelow || place == kBelowTwo || place == kIotaSubscript;
  if (!above && !below && place != kThrough) {
    return move;
  }
  const std::int32_t bottom = mark.top - mark.height;
  // If a mark above would touch the letter, raise it until the gap equals the
  // font's gap between the mark and an x. If the font leaves no such gap, the
  // mark touches the letter.
  if (above && bottom <= top_) {
    move.up = top_ - std::min(font.xHeight, bottom);
  } else if (below && mark.top >= bottom_) {
    move.up = std::min<std::int32_t>(bottom_, 0);
  }
  if (place != kAboveTwo && place != kBelowTwo) {
    std::int32_t middle = middle_;
    if (font.italic) {
      middle += ((2 * (mark.top + move.up)) - mark.height - middleRow_) / kItalicRowsToAPixel;
    }
    // The numerator is twice the distance from the middle of the mark's bitmap
    // to `middle`. It does not depend on the origin, so a mark is in the same
    // place on every such letter.
    move.right = (middle - (2 * mark.left) - mark.width) / 2;
  }
  top_ = std::max(top_, mark.top + move.up);
  bottom_ = std::min(bottom_, bottom + move.up);
  return move;
}

}  // namespace bn::layout
