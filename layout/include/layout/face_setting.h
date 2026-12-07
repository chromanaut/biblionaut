#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "draw/fixed.h"
#include "draw/font.h"
#include "draw/marker.h"
#include "epub/bundle.h"
#include "epub/segment.h"
#include "layout/chapter_hyphenators.h"
#include "layout/chapter_pager.h"
#include "layout/face_measure.h"
#include "layout/list_marker.h"

// What a block of a chapter comes to on a page that is set in the faces of
// a fonts image (draw/font.h): the answers the pager asks for
// (layout/chapter_pager.h), by the rules a book is read by. It gives each
// run of a block's text one of the measure's style numbers
// (layout/face_measure.h), and the number its face.
//
// What the reader chose comes first (ReadingChoices): serif or sans, a size
// in pixels, and how wide and high a page's text is.
//
// Sizes. An image has faces at some sizes and no others. The sizes at which
// it has a regular face of the kind the reader chose are the steps text is
// set at, kMostSteps of them at the most, the smallest. The reader's size is
// the step nearest what was asked for. A run's text is wanted at the
// reader's size, by what its block's record says its size is of that, by
// what the run's style says its size is of the block's; and it is set at
// the step nearest to that, the smaller of two that are as near. So text
// wanted smaller than the lowest step is set at the lowest, and text wanted
// larger than the top one at the top.
//
// Faces. A book's own fonts are never drawn with. A book says what kind of
// face a run is in (its class: epub::CssFamilyClass), and what is kept of
// that is the difference between one kind and another, not the kind:
//
//   - the kind most of the book's text is in, its body class, is set in the
//     kind of face the reader chose, and text the book sets in the other
//     kind in the other;
//   - text in a monospace face is in the monospace face;
//   - text in a face drawn after handwriting is in the reader's kind with
//     its italic turned over: italic where the run is upright, and upright
//     where it is italic;
//   - text whose face nothing is known of, and all text while the book's
//     body class is not known, is in the reader's kind.
//
//   the book's body    the reader chose    unset or serif    sans
//   serif              serif               serif             sans
//   serif              sans                sans              serif
//   sans               sans                serif             sans
//   sans               serif               sans              serif
//
// A run is bold or italic as its style says. Of the kind, the style and the
// step that come of all this, the image's nearest face is taken
// (draw::FontImage::Nearest()): where it has no bold italic, the bold. Where
// it has no face of the kind at that step at all, the reader's kind is
// taken. The face's fallback is the image's fallback face at the same step.
//
// A run the book sets in small capitals is in its face's small capitals
// (FaceMeasure::SetSmallCapitals()): its small letters a to z are drawn as
// the face's small capitals where the face has them, and as they are
// written where it has not, as in a monospace face or IBM Plex; capitals,
// figures and other letters are as they are written. It is set in a number
// of its own, as raised text is, since its widths are its own.
//
// So is a run the book sets with old-style figures
// (FaceMeasure::SetOldstyleFigures()): its figures 0 to 9 are drawn as the
// face's old-style figures where the face has them, and as they are written
// where it has not, as in a monospace face.
//
// Numbers. The measure has FaceMeasure::kMostStyles numbers, which is as
// many faces as a block is set in. A run whose face already has a number
// takes it. Another is given a number no run of the block has taken yet,
// the one used least lately, and the number is given the face. Where every
// number is taken, the run is set in the block's own face, which is the
// face of text of the block that says nothing of how it is set; and such
// runs are counted (RunsGivenUp()).
//
// A face has glyphs once it is held (draw::FontImage::Hold()), and is held
// here when a number is first given it. A run whose face cannot be held is
// set in the block's own face too, and counted (RunsNotHeld()). If that
// cannot be held either, it is set in whatever face was used last; and with
// no face at all its text takes no room and is not drawn. Nothing here gives
// a face up: whoever has the image does (draw::FontImage::ReleaseFaces()),
// between one page and the next, and says so (Forget()).
//
// The pager asks of a block's record before it asks of any of the block's
// runs, and of the run that says nothing before the rest. So the numbers a
// block's runs are given are the same each time the block is gone through
// from its start, which is how it is set and how whoever draws it reads it
// again.
//
// Lengths. A length is three amounts added (epub::StyleLength). An em is the
// reader's size. A pixel as a book writes one is a sixteenth of the reader's
// size: a book that asks for 16 pixels is asking for the size text is read
// in, whatever that is on the panel. A percentage is of how wide the page's
// text is. A length comes to a whole number of pixels, the nearest.
//
// A book's spacing was written for screens wider and higher than a page
// of the reader's, and is held to what such a page can give, by the limits
// the reader chose (ReadingChoices::spacing, layout/chapter_pager.h:
// SpacingLimits), with the arithmetic every setting shares
// (CenteredMargins(), HeldSides(), HeldSpace(), HeldLineHeight()).
//
// A block's lines are as wide as the page's text less its margins to left
// and right, and its first line less its indent as well. Each margin is
// held to its limit, however many blocks the block is inside, and the
// indent to its own, taken from the margin as held; one that hangs out goes
// back as far as the edge of the page's text at the most. No line is wider
// than the page's text, or narrower than a tenth of it. Widths are given in
// the measure's unit, FaceMeasure::kUnitsToAPixel to a pixel, and heights
// and spaces in pixels.
//
// A line is as high as its block says, a multiple of the step its own text
// is set at or a length, held to its limits. Where the block says nothing,
// or says `line-height: normal` (SaysLineHeight()), it is what the regular
// face of the reader's kind at that step gives from one baseline to the
// next, so that a paragraph the book sets in the other kind of face has
// lines as far apart as the rest.
//
// The space above a block and the space after it are the lengths its record
// gives, never less than nothing, and held to their limit.
//
// A block that is a picture has lines as high as the picture, made smaller
// to fit the page's width if it is wider and held to the page's height; as
// high as the document declares it, where its size is not known; and
// kUnknownPicture pixels where neither is said.
//
// A run's words are broken by the hyphenator of its language, as whoever
// opened the chapter worked out (layout/chapter_hyphenators.h,
// HyphenateIn()), and not at all where no hyphenator is of it; a heading's
// are not broken, and a line of one ends only where a word does, but for a
// word wider than the line.
//
// Raised and lowered text. A run its style says is raised stands above the
// baseline by a third of its block's step and a pixel, and one that is
// lowered below it by a fifth of the step and a pixel, each third or fifth
// to the nearest pixel; one said to be both stands as far as the two come
// to together, as text lowered inside text that is raised does. Those are
// the amounts Blink moves `vertical-align: super` and `sub` by, of the size
// of the text the run is inside, where here it is of the block's step,
// since a run's record does not say what it is inside. The run is set at
// whatever step its own size comes to, and its number is the measure's
// style of its face and how far it stands (FaceMeasure::SetRise()), apart
// from text of the same face that stands elsewhere. Its line is as high as
// it would be without it.
//
// Where a block's lines stand (PlaceOf()), for whoever draws them; how
// they are justified is the reader's to choose (ReadingChoices::
// justification): as the book says, ragged, where a block the book spreads
// to both sides stands at the side lines start from, or justified, where a
// block that stands at that side, by the book's word or for want of one, is
// spread to both sides. Under all three a block the book sets in the middle,
// at the right or at the end stays so, and a heading is never spread for
// the reader. Where lines break is the same whichever is chosen. A line
// begins as far from the left edge of the page's text as the block's margin
// to the left comes to, and the first line as much further on as its
// indent, or back, as far as the edge. Lines stand to the left, to the
// right, in the middle or spread to both sides as the block's record says;
// where it says the side lines start from, or nothing, that is the left,
// and the right in a block read from right to left. A line's baseline is
// where the regular face of the reader's kind at the block's step would
// have it in a line as high as the block's: the face's ascent down from the
// line's top, and half of what the line is higher than the face's ascent
// and descent together, which may be less than nothing.
//
// A capital that a block's record says is dropped (Dropped(), and so
// MeasureDropped()) stands beside as many of the block's first lines as
// its size says (DroppedLines()). It is drawn from the image's outlines
// (draw/letter.h), in the face of outlines of its run's kind nearest its
// style, at the size at which its capitals are as high as the lines it
// stands beside less one, by the block's line height, and the text's
// capitals besides: the capitals of the regular face of outlines of the
// reader's kind, at the block's step. So its top is level with the tops of
// the first line's capitals, and it stands on the baseline of the last line
// beside it. Its ink begins at the side of the block lines start from, as a
// book's floated first letter does, each of its characters a whole pixel on
// from the one before by its advance; and the lines beside it, the first
// among them, are as wide as the block's lines after its first less as far
// as its ink goes and a space of a third of the block's step, in whole
// pixels: the first line loses its indent. It is not dropped, and is set
// in its line at the step its size comes to, where a character of it has no
// outline, its face of outlines cannot be held, its picture would be more
// than 255 pixels across or down, or the lines beside it would be narrower
// than a tenth of the page's text.
//
// The marker before an item of a list (Marker()) stands outside the item, as
// CSS has a marker by default: it ends a space of the block's own face
// before where the item's first line begins, or, in a block read from right
// to left, begins a space after where it ends. A marker is its text
// (layout/list_marker.h) in the block's own face: a number or letters, and
// a disc, a circle or a square where the face itself has its character,
// U+2022, U+25E6 or U+25AA. One it has no character for is drawn
// (draw/marker.h), even where its fallback has the character, so that a
// marker is the size it is made to be: in the box of the face's bullet,
// the disc and the circle as large as that and the square seven eighths of
// it, in its middle, each going on as far as the bullet does. A
// face with no bullet has the box of a disc half its x-height and a pixel
// across, its middle half the x-height above the baseline, with a quarter
// of its width on either side. A marker whose block leaves
// less room to its left than it takes reaches past the page's text, into
// the room the panel has beside it (ReadingChoices::pageMargin) and no
// further: where that is too little, the lines of the item's block are
// moved in by what it lacks, as far as leaves them a tenth of the page's
// text, from the left, or in a block read from right to left from the
// right. MeasureBlock() works that out, measuring the marker in the
// block's own face, which it gives its number then; and PlaceOf(),
// Dropped() and Marker() have the block's lines where it moved them.
//
// A rule that the book shows as a line (epub::kBreakRuleLine) is drawn
// (Rule()) as a scene's break is: a line a CSS pixel thick, which is a
// sixteenth of the reader's size and a pixel at the least, across the
// middle of the empty line the pager gave the rule; as wide as the book
// says where it centres the rule with a width, and otherwise a quarter as
// wide as the block's lines, in the middle of them. In a row of a table
// set side by side, the cell's columns stand for the block's lines. A rule
// the book shows as space is that empty line and nothing more.
//
// Text that is underlined or struck through has its line where its face's
// font puts it (Lines()), as the fonts image says (draw::FontImage::
// Lines()). Where the image says nothing of a line, it is worked out from
// the face: an underline a tenth of its size below the baseline, a line
// through the text at three fifths of its x-height, which is where the
// presets' fonts all put theirs, and each a CSS pixel thick, a sixteenth of
// the size. A line is held to a pixel thick at the least and a quarter of
// the size at the most, and to no further from the baseline than the size.
//
// What it does not do: small capitals the fonts image has not (made-up
// ones, capitals of a smaller size); a block that is narrower than its
// place and stands in the middle of it; or the order of text read from
// right to left.
//
// What a dropped capital comes to goes through the outline of each of its
// characters once, kMostDroppedGlyphs of them at the most
// (draw::OutlineReader::kMostPoints points each). No other call does much:
// what a block or a run comes to looks at each step and
// each number once, and finding a face looks at each face of the image
// once (draw::FontImage::kMostFaces at the most). Choose() looks at each
// face once for each step it keeps. Used by one task.

namespace bn::layout {

// The kind of face most of a book's text is in.
enum class BodyClass : std::uint8_t {
  kUndetermined = 0,  // Not every chapter is imported yet.
  kSerif,
  kSans,
};

// "undetermined", "serif" or "sans".
const char* BodyClassName(BodyClass body) noexcept;

// The body class of a book whose chapters come to `totals`: sans where more
// of its text is in a sans face than is in a serif one and in none named
// together, and serif otherwise, as a book with no text is. Undetermined
// while any chapter is not imported.
BodyClass BodyClassOf(const epub::BundleTotals& totals) noexcept;

// What the reader chose, and the page.
// How the reader would have lines stand that a book sets at the side lines
// start from, or spreads to both sides.
enum class Justification : std::uint8_t {
  kRagged = 0,  // At the side lines start from, a block the book spreads too.
  kAsTheBook,   // As the book says.
  kJustified,   // Spread to both sides, a block the book sets at the side lines start from, or says nothing of, too.
};

// "ragged", "as the book says" or "justified".
const char* JustificationName(Justification justification) noexcept;

// Room beside a page's text for any list's marker, as a page that is not
// shown on a panel has (ReadingChoices::pageMargin).
inline constexpr std::uint16_t kAnyMargin = 65535;

struct ReadingChoices {
  // Serif or sans. Anything else is taken as serif.
  draw::FaceRole kind = draw::FaceRole::kSerif;
  // The size text is read at, in pixels: the nearest step is taken.
  std::uint16_t size = 30;
  BodyClass body = BodyClass::kUndetermined;
  // How wide a page's text is, and how high, in pixels. The width is held
  // to FaceMeasure::kMostPixels.
  std::uint16_t pageWidth = 0;
  std::uint16_t pageHeight = 0;
  // How much room the panel has beside the page's text, to its left and to
  // its right, in pixels: a list's marker reaches no further past the
  // page's text, and the lines of an item whose marker would are moved in.
  std::uint16_t pageMargin = kAnyMargin;
  // How lines stand that the book sets at the side lines start from, or
  // spreads to both sides.
  Justification justification = Justification::kAsTheBook;
  // How far a book's spacing is let go on the page.
  SpacingLimits spacing;
};

// How a block's lines stand between its sides.
enum class LineAlign : std::uint8_t { kLeft = 0, kRight, kCentre, kJustified };

// Where a block's lines stand on a page, in pixels.
struct BlockPlace {
  // From the left edge of the page's text to where the first line may
  // begin, and every line after it; and how wide each may be, as
  // BlockMeasures has them.
  std::uint16_t firstLeft = 0;
  std::uint16_t restLeft = 0;
  std::uint16_t firstWidth = 0;
  std::uint16_t restWidth = 0;
  LineAlign align = LineAlign::kLeft;
};

// The marker before an item of a list, as it is drawn.
struct ListMarker {
  // Whether it is drawn as a picture of `shape` (draw::PaintMarker()), and
  // not as its text.
  bool picture = false;
  draw::MarkerShape shape = draw::MarkerShape::kDisc;
  // Its text (MarkerText()), and the measure's style it is in.
  std::array<char, kMostMarkerBytes> bytes{};
  std::uint8_t size = 0;
  std::uint16_t style = 0;
  // Pixels from the left edge of the page's text to where its pen begins,
  // less than nothing where it stands left of that; and how far it goes on
  // from there.
  std::int32_t pen = 0;
  std::uint16_t advance = 0;
  // A picture's size, and where its top left corner goes: so many pixels on
  // from the pen and up from the baseline, as a glyph's (draw::Glyph).
  std::uint8_t width = 0;
  std::uint8_t height = 0;
  std::int8_t left = 0;
  std::int8_t top = 0;

  std::string_view Text() const noexcept { return {bytes.data(), size}; }
};

// The line a rule is drawn as (Rule()), in pixels: from the left edge of
// the page's text, and down from the top of the rule's line.
struct RuleLine {
  std::uint16_t left = 0;
  std::uint16_t width = 0;
  std::uint16_t top = 0;
  std::uint8_t thickness = 0;
};

// The most characters a dropped capital has.
inline constexpr std::size_t kMostDroppedGlyphs = 3;

// A capital that is dropped, as it is drawn.
struct DroppedLetter {
  // How many of the block's first lines it stands beside: with none, it is
  // not dropped.
  std::uint8_t lines = 0;
  // How much narrower those lines are, in pixels: its ink, and the space
  // between it and them; and how far its ink goes, from its left.
  std::uint16_t width = 0;
  std::uint16_t ink = 0;
  // Its face of outlines, which is held, and its size in pixels to the em.
  draw::OutlineFace face;
  draw::Fixed size = 0;
  // Its glyphs, and where the pen is for each: pixels on from where its
  // ink begins, as a glyph's left is from its pen (draw::LetterMeasures).
  std::uint8_t glyphs = 0;
  std::array<draw::OutlineGlyph, kMostDroppedGlyphs> glyph{};
  std::array<std::int16_t, kMostDroppedGlyphs> pen{};
  // How far below the baseline of the block's first line it stands on its
  // own, in pixels.
  std::int32_t below = 0;
};

class FaceSetting final : public BlockSetting {
 public:
  // The most sizes text is set at.
  static constexpr std::size_t kMostSteps = 16;
  // The most faces a block is set in.
  static constexpr std::size_t kMostFaces = FaceMeasure::kMostStyles;
  // What ending a line inside a word costs.
  static constexpr std::uint32_t kHyphenPenalty = 12100;
  // How high a picture is of which nothing is known, in pixels.
  static constexpr std::uint16_t kUnknownPicture = 100;

  // A face of the image, as its kind, its style and its size say which; and
  // how many pixels above the baseline text in it stands, below it where
  // that is less than nothing.
  struct Which {
    draw::FaceRole kind = draw::FaceRole::kSerif;
    std::uint8_t style = 0;
    std::uint16_t size = 0;
    std::int16_t rise = 0;
    bool smallCapitals = false;    // Its small letters drawn as its small capitals.
    bool oldstyleFigures = false;  // Its figures drawn as its old-style figures.

    bool operator==(const Which&) const noexcept = default;
  };

  // `image` is open, and `measure` is what the pager's setter measures
  // with. Both outlast this, and the measure's faces are set by nothing
  // else while this is in use.
  FaceSetting(draw::FontImage& image, FaceMeasure& measure) noexcept;

  // Takes what the reader chose. False, and then every question is answered
  // as of a page with no faces, if the image has no regular face of the
  // kind chosen at any size. What was known of faces is forgotten.
  [[nodiscard]] bool Choose(const ReadingChoices& choices) noexcept;

  // The sizes text is set at, smallest first; and the reader's.
  std::span<const std::uint16_t> Steps() const noexcept { return std::span(steps_).first(stepCount_); }
  std::uint16_t Size() const noexcept { return size_; }

  // The image's faces were given up: no number has a face any more.
  void Forget() noexcept;

  // Which hyphenator breaks the words of each of the languages of the
  // chapter in hand: none for any, until this is told. Choose() leaves it
  // as it is.
  void HyphenateIn(const ChapterHyphenators& hyphenators) noexcept { hyphenators_ = hyphenators; }

  // The step text is set at that is wanted at so many thousandths of the
  // reader's size, by so many thousandths again.
  std::uint16_t StepFor(std::uint16_t blockSize, std::uint16_t runSize) const noexcept;
  // The face a run of a block is wanted in, as the image has it, and how
  // far it stands from the baseline: of no size if there are no steps.
  Which FaceFor(const epub::SegmentBlock& block, const epub::RunStyle& run) const noexcept;
  // How many pixels above the baseline a run of a block stands, as raised
  // or lowered text does: below it where that is less than nothing.
  std::int16_t RiseOf(const epub::SegmentBlock& block, const epub::RunStyle& run) const noexcept;
  // A length in pixels, the nearest.
  std::int32_t Pixels(const epub::StyleLength& length) const noexcept;

  // Where the lines of a block stand; and how far down from the top of one
  // of its lines the baseline is, in a line `lineHeight` high. Neither
  // asks anything of the image's faces but their metrics, or changes
  // anything. The lines of a block with a marker stand where the block
  // whose record was last asked of had them moved in for its marker.
  BlockPlace PlaceOf(const epub::SegmentBlock& block) const noexcept;
  std::int16_t Baseline(const epub::SegmentBlock& block, std::uint16_t lineHeight) const noexcept;

  // What a block's dropped capital comes to, and where its glyphs go:
  // `capital` is its characters, and `run` the style item they stand
  // under. False, and the letter stands beside no line, if it is not
  // dropped. Asks nothing of the measure's numbers, so it may be asked at
  // any time; it holds the letter's face of outlines, and the text's.
  [[nodiscard]] bool Dropped(const epub::SegmentBlock& block, const epub::RunStyle& run, std::string_view capital,
                             DroppedLetter& letter) noexcept;

  // The marker that stands before the first line of a block that is the
  // first of an item of a list, and where it goes: `style` is the
  // measure's number the block's own face has, which the pager gave the run
  // that says nothing. False, and no marker, for a block whose record has
  // none, or none that is known, or with no steps. Gives the measure no
  // face, and measures the marker's text.
  [[nodiscard]] bool Marker(const epub::SegmentBlock& block, std::uint16_t style, ListMarker& marker) noexcept;

  // The line a rule is drawn as, in the rule's line `lineHeight` high,
  // whose `left` and `room` are its ChapterLine's: in a row of a table set
  // side by side, where its cell's columns begin and how wide they are, in
  // the measure's unit, and a room of 0 for a line of no such row. False,
  // and no line, for a block that is no rule, a rule the book shows as
  // space, or one with no width. Asks nothing of the image's faces.
  [[nodiscard]] bool Rule(const epub::SegmentBlock& block, std::uint16_t lineHeight, std::uint16_t left,
                          std::uint16_t room, RuleLine& rule) const noexcept;

  // Where text in `style`, a number MeasureRun() gave, has an underline and
  // a line through it: the top of each, in pixels up from the text's
  // baseline, and how thick. Both 0 thick for a style whose face is none.
  // Asks the image of the style's face, and nothing more.
  draw::FaceLines Lines(std::uint16_t style) const noexcept;

  void MeasureBlock(const epub::SegmentBlock& block, BlockMeasures& measures) noexcept override;
  void MeasureRun(const epub::SegmentBlock& block, const epub::RunStyle& run, RunMeasures& measures) noexcept override;
  void MeasureDropped(const epub::SegmentBlock& block, const epub::RunStyle& run, std::string_view capital,
                      DroppedMeasures& measures) noexcept override;
  std::uint16_t PictureHeight(const epub::SegmentBlock& block, const epub::StyleLength& width,
                              const epub::StyleLength& height, const epub::SegmentPicture* picture) noexcept override;

  // How many times a number has been given a face; and how many runs were
  // set in their block's own face, because the block had a face for every
  // number already, or because their face could not be held.
  std::uint32_t FacesSet() const noexcept { return facesSet_; }
  std::uint32_t RunsGivenUp() const noexcept { return runsGivenUp_; }
  std::uint32_t RunsNotHeld() const noexcept { return runsNotHeld_; }

 private:
  // One of the measure's numbers.
  struct Number {
    bool has = false;        // It has a face,
    Which which;             // which is this one;
    bool taken = false;      // a run of the block in hand has taken it;
    std::uint32_t used = 0;  // and when it was last taken.
  };

  // How wide a block's lines may be and where they may begin, in pixels.
  struct Sides {
    std::int64_t firstLeft = 0;
    std::int64_t restLeft = 0;
    std::int64_t first = 0;
    std::int64_t rest = 0;
  };
  // A block's, the lines of a block with a marker where itemIn_ moves them.
  Sides SidesOf(const epub::BlockStyle& said) const noexcept;
  // How far the lines of a block are to be moved in for its marker to stay
  // within the page's margin, in pixels: none for a block with no marker.
  // Gives the block's own face its number.
  std::uint16_t ItemIn(const epub::SegmentBlock& block) noexcept;
  // How high a block's lines are, in pixels, and a pixel at the least.
  std::uint16_t LineHeightOf(const epub::BlockStyle& said) const noexcept;
  // How wide a character of a block's text is, about, in the measure's unit:
  // what a table's columns are measured in.
  std::uint16_t CharacterWidth(const epub::BlockStyle& said) const noexcept;

  // The step nearest a size in thousandths of a pixel; 0 with no steps.
  std::uint16_t NearestStep(std::uint64_t wanted) const noexcept;
  // The number that has `which`, or kMostFaces.
  std::size_t NumberOf(const Which& which) const noexcept;
  // Gives `which` a number no run of the block in hand has taken, holds its
  // face and sets it: the number, or kMostFaces if there is none to give
  // (`full`) or the face cannot be held.
  std::size_t Give(const Which& which, bool& full) noexcept;
  std::uint16_t Take(std::size_t number) noexcept;
  // The number runs are set in that cannot have their own face.
  std::uint16_t OwnNumber(const epub::SegmentBlock& block) noexcept;

  draw::FontImage& image_;
  FaceMeasure& measure_;
  ReadingChoices choices_;
  std::array<std::uint16_t, kMostSteps> steps_{};
  std::size_t stepCount_ = 0;
  std::uint16_t size_ = 0;
  std::array<Number, kMostFaces> numbers_{};
  // How far the lines of the block whose record was last asked of are
  // moved in for its marker.
  std::uint16_t itemIn_ = 0;
  ChapterHyphenators hyphenators_;
  std::uint32_t clock_ = 0;
  std::uint32_t facesSet_ = 0;
  std::uint32_t runsGivenUp_ = 0;
  std::uint32_t runsNotHeld_ = 0;
};

}  // namespace bn::layout
