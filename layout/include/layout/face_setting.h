#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

#include "draw/fixed.h"
#include "draw/font.h"
#include "draw/marker.h"
#include "epub/segment.h"
#include "layout/block_setting.h"
#include "layout/chapter_hyphenators.h"
#include "layout/face_measure.h"
#include "layout/file_capital.h"
#include "layout/list_marker.h"
#include "layout/reading_choices.h"

// The measurements of a chapter's blocks on a page laid out in the faces of a
// fonts image (draw/font.h): the answers that the pager requests
// (layout/block_setting.h), by the rules for reading a book. It assigns each
// run of a block's text one of the measure's style numbers
// (layout/face_measure.h), and assigns that number the run's face.
//
// The setting starts from the reader's choices (ReadingChoices): serif or sans,
// a size in pixels, and the width and height of the page's text.
//
// Sizes. An image has faces at some sizes and no others. The steps that text is
// laid out at are the sizes at which the image has a regular face in the family
// the reader chose: at most kMostSteps of them, the smallest. The reader's size
// normally falls on the nearest step. With a scalable source it can be any
// whole pixel in the given range. A run's target size is the
// reader's size, multiplied by the proportion that the block's record states
// as the block's size, multiplied by the proportion of that size that the run's
// style states as the run's size. The setting lays out the run's text at the
// step nearest to that target, and at the smaller of two equally near steps. So
// text whose target is below the lowest step is laid out at the lowest step,
// and text whose target is above the top step is laid out at the top step.
//
// Faces. ResolveRun (layout/font_resolver.h) maps the book's family class
// to a family in the catalog. It substitutes the reader's chosen family for
// the body class and keeps the contrast with the opposite class. ResolveFace
// selects the nearest style in that family at the run's step. If no style
// applies, it tries the reader's family. The measure uses the image's
// fallback face at the same step for characters the selected face lacks.
//
// A run that the book sets in small capitals uses its face's small capitals
// (FaceMeasure::SetSmallCapitals()): its lowercase letters a to z are drawn as
// the face's small capitals where the face has them, and as written where it
// does not, as in a monospace face or IBM Plex; capitals, figures and other
// letters are drawn as written. Such a run has a number of its own, as raised
// text does, because its letters have different widths.
//
// So does a run that the book sets with old-style figures
// (FaceMeasure::SetOldstyleFigures()): its figures 0 to 9 are drawn as the
// face's old-style figures where the face has them, and as written where it
// does not, as in a monospace face.
//
// So does a run whose letters the book spaces (`letter-spacing`,
// FaceMeasure::SetLetterSpacing()). The setting makes the amount proportional
// to the step that the run is laid out at, which may be far from the size that
// the book asks for; holds it to its limits (SpacingLimits), which are
// proportions of that step too; and rounds it to a whole pixel, so that any two
// letters are the same distance apart throughout the run. An amount that comes
// to no pixel needs no number of its own.
//
// Numbers. The measure has FaceMeasure::kMostStyles numbers, which is the most
// faces a block can be laid out in. A run whose face already has a number takes
// that number. The setting assigns any other run a number that no run of the
// block has taken yet, the least recently used one, and assigns the number the
// run's face. Where every number is taken, the run is laid out in the block's
// own face, which is the face of the block's text whose style specifies
// nothing, and the setting counts such runs (RunsGivenUp()).
//
// A face has glyphs once it is held (draw::FontImage::Hold()), and the setting
// holds a face when it first assigns the face a number. A run whose face the
// setting cannot hold is laid out in the block's own face too, and the setting
// counts it (RunsNotHeld()). If the setting cannot hold that face either, the
// run is laid out in whichever face was used last; with no face at all, its
// text takes no room and is not drawn. The setting never releases a face: the
// code that owns the image releases its faces (draw::FontImage::ReleaseFaces())
// between one page and the next, and then calls the setting's Forget().
//
// The pager requests the measures of a block's record before those of any of
// the block's runs, and requests those of the run whose style specifies nothing
// before the rest.
// So a block's runs receive the same numbers each time a caller reads the block
// from its start, as the pager does to lay the block out and the drawing code
// does to draw it.
//
// Lengths. A length is the sum of three amounts (epub::StyleLength). An em is
// the reader's size. A pixel, as a book writes one, is a sixteenth of the
// reader's size: a book that specifies 16 pixels specifies the size that text
// is read in, whatever that is on the panel. A percentage is a percentage of
// the width of the page's text. The setting rounds a length to the nearest
// whole pixel.
//
// A book's spacing was written for screens wider and taller than a reader's
// page. The setting holds it to what such a page can accommodate, by the limits
// that the reader chose (ReadingChoices::spacing, layout/spacing_limits.h:
// SpacingLimits), with the arithmetic that every setting shares
// (CenteredMargins(), HeldSides(), HeldSpace(), HeldLineHeight()).
//
// A block's lines are as wide as the page's text minus the block's left and
// right margins, and its first line is also narrower by its indent. The setting
// holds each margin to its limit, however many blocks contain the block, and
// holds the indent to its own limit, measured from the margin as held; a
// hanging indent reaches back at most to the edge of the page's text. No line
// is wider than the page's text or narrower than a tenth of it. Widths are in
// the measure's unit, FaceMeasure::kUnitsToAPixel to a pixel, and heights and
// spaces are in pixels.
//
// A line is as high as its block specifies, as a multiple of the step at which
// its text is laid out or as a length, held to its limits. Where the block
// specifies nothing, or specifies `line-height: normal` (SaysLineHeight()), a
// line is as high as the distance from one baseline to the next in the regular
// face of the reader's family at that step, so that a paragraph that the book
// sets in the other class of face has lines as far apart as the rest.
//
// The space above a block and the space after it are the lengths that the
// block's record states, never negative, and held to their limit.
//
// A block that is a picture has lines as high as the book declares the
// picture, or as its declared width makes it, keeping the picture's shape; as
// high as the picture's own pixels where the book declares neither; scaled down
// to fit the block's first line where it is wider; and held to the page's
// height. A length in CSS pixels counts as that many of the panel's pixels, and
// a percentage of the height counts for nothing. Where the picture's size is not
// known, its lines are as high as the book declares it, or kUnknownPicture
// pixels. The setting knows nothing of a table's cells: in a row laid out side
// by side, it sizes the picture against the block's lines on the page, and the
// page drawer fits a picture wider than its cell to the cell, leaving its line
// higher than the picture (docs/face-setting.md).
//
// An inline picture that does not stand on a line of its own is as large beside
// the text around it as the book shows it beside a text of 16 pixels
// (BookPictureSize()): a CSS pixel is a sixteenth of the size of the face that
// the text around it is in. It keeps its shape, and is held to the block's line
// height and to the narrower of the block's first line and its other lines, or
// to its cell's room less the first line's indent; where it is larger, it is
// scaled down. It stands on the baseline, and where it is higher than the line
// is above the baseline, it reaches down from the line's top (FitInline()). A
// picture whose size the chapter does not record is a character of the text
// around it, which the face draws as a character it lacks. A drop cap replaces
// the first line's indent, so the room beside it limits the width of every
// inline picture of the block.
//
// The hyphenator of a run's language breaks the run's words, as the code that
// opened the chapter worked out (layout/chapter_hyphenators.h, HyphenateIn()).
// Nothing breaks the words of a run in a language that no hyphenator serves, or
// of a heading: a line of a heading ends only where a word ends, except for a
// word wider than the line.
//
// Raised and lowered text. A run whose style states it is raised stands a third
// of its block's step plus one pixel above the baseline, and a run that is
// lowered stands a fifth of the step plus one pixel below it, with each third
// or fifth rounded to the nearest pixel. A run that is both raised and lowered
// moves by the sum of the two, as lowered text inside raised text does. Blink
// moves `vertical-align: super` and `sub` by those amounts of the size of the
// text that contains the run. Here they are amounts of the block's step,
// because a run's record does not record what contains the run. The run is laid
// out at the step nearest to its own size. Its number stands for the measure's
// style of its face and how far it is raised or lowered
// (FaceMeasure::SetRise()), so it differs from the number of text in the same
// face at another height. Raised or lowered text leaves its line as high as the
// line would be without it.
//
// PlaceOf() returns where a block's lines are placed, for the code that draws
// them. The reader chooses how lines are justified
// (ReadingChoices::justification), with three options. "As in the book" keeps
// the book's alignment. "Ragged" aligns to the start side a block that the book
// justifies. "Justified" justifies a block that is aligned to the start side,
// whether the book specifies that side or specifies nothing. Under all three, a
// block that the book centers, aligns right or aligns to its end side keeps
// that alignment, and the reader's choice never justifies a heading. Lines
// break where the costs of hyphens for the block's alignment make them
// cheapest (ReadingChoices::raggedHyphens and justifiedHyphens), so a block
// can break differently when the option changes whether it is justified. A
// line begins the block's left margin away from the left edge of the page's
// text, and the first line begins further in by its indent, or further out
// by a negative indent, but never beyond that edge. Lines are aligned left,
// aligned right, centered or justified as the block's record specifies; where
// the record specifies the start side, or nothing, they are aligned left, or
// right in a block read from right to left. A line's baseline is where the
// regular face of the reader's family at the block's step would put it in a line
// as high as the block's: the face's ascent below the line's top, plus half of
// the amount by which the line is taller than the face's ascent and descent
// together, which may be negative.
//
// A drop cap, which a block's record marks as dropped (Dropped(), and so
// MeasureDropped()), is as tall as the number of the block's first lines that
// its size calls for (DroppedLines()). Where the setting reads font files
// (layout::RunFaceSource), the glyphs come from the file of the capital's own
// face. Otherwise they come from the image's outlines (draw/letter.h), in the
// outline face of the run's family nearest to its style.
// Its size is the one at which its capitals are as tall as the block's line
// height times one less than that number of lines, plus the height of the
// text's capitals: the capitals of the regular face of the reader's
// family, at the block's step. So its top is level with the tops of the first
// line's capitals, and it stands on the baseline of the last of those lines.
// It stands beside those lines, and beside more where it has a tail, as a Q
// or a J has. Its ink may reach below its baseline as far as the next line's
// text leaves room: the line height less the ascent of the text's face, and
// at least that face's descent. Where the ink reaches further, one more line
// stands beside the capital for each line that the ink reaches into, so that
// no text is laid out over the tail. Its ink begins at the block's start side,
// as a book's floated first letter does, and each of its characters begins a
// whole number of pixels after the one before it, by the previous character's
// advance. The lines beside it, including the first, are as wide as the block's
// lines after its first, minus the width of its ink and a gap of a third of the
// block's step, in whole pixels; the first line loses its indent. It is not
// dropped, and is laid out in its line at the step nearest to its size, where a
// character of it has no outline, the setting cannot open its face, its
// picture would be more than 255 pixels wide or tall, or the lines beside it
// would be narrower than a tenth of the page's text.
//
// A drop cap that is a picture (a decorated initial) stands beside as many of
// the block's first lines as the size at which the book shows it calls for
// (DroppedPictureLines()). The setting sizes it as it sizes a letter: as tall
// as the block's line height times one less than that number of lines, plus
// the height of the text's capitals, and as wide as that height makes it, in
// proportion to its own size. So its top is level with the tops of the first
// line's capitals, it stands on the baseline of the last of those lines, and
// it is the same size beside the text at every size of the text. Where neither
// a font file nor an outline face gives the height of the text's capitals, the
// ascent of the text's face takes its place. The picture stands at the
// block's start side, and the lines beside it are narrower by its width and
// the same gap as a letter's. It is not dropped where its size calls for no
// line (a picture too small, too wide, or of a size that the chapter does not
// record), or where the lines beside it would be narrower than a tenth of the
// page's text.
//
// The marker before an item of a list (Markers()) stands outside the item, as a
// CSS marker does by default: it ends one space of the block's own face before
// the start of the item's first line, or, in a block read from right to left,
// begins one space after the end of that line. Where the item begins with a
// drop cap, the capital takes the place of the first line's indent, and the
// marker stands that far outside the capital instead. Where the block is also
// the first block of items around the item (epub::OuterMarker), each of their
// markers stands on the same line, outside its own item: it ends one space
// before the item's start side, where the setting holds the item's margin as
// it holds the block's (HeldSides()), or one space before the marker inside it
// if that marker reaches further out, so that no two markers overlap. In a
// block read from right to left, each begins one space after its item's end
// side, or after the marker inside it. A marker is its text
// (layout/list_marker.h) in the block's own face: a number or letters, and a
// disc, a circle or a square where the face itself has the character, U+2022,
// U+25E6 or U+25AA. A shape that the face has no character for is drawn
// (draw/marker.h), even where the face's fallback has the character, so that
// the marker has the size the setting assigns it. The shape goes in the box of
// the face's bullet: the disc and the circle as large as the box, and the
// square seven eighths of it, centered in the box, each advancing as far as the
// bullet does. For a face with no bullet, the box is that of a disc half the
// face's x-height plus one pixel across, centered half the x-height above the
// baseline, with a quarter of the disc's width on either side. A marker whose
// block leaves less room to its left than the marker takes reaches past the
// page's text into the room that the panel has beside it
// (ReadingChoices::pageMargin), and no further. Where that room is too small
// for the marker that reaches furthest, the setting moves the lines of the
// item's block, and the markers with them, in by the shortfall, from the left,
// or from the right in a block read from right to left, but not so far that
// they are narrower than a tenth of the page's text. MeasureBlock() works this
// out, measuring the markers in the block's own face and assigning that face
// its number at that point; and PlaceOf(), Dropped() and Markers() report the
// block's lines where it moved them.
//
// A rule that the book shows as a line (epub::kBreakRuleLine) is drawn (Rule())
// as a scene break is: a line one CSS pixel thick, which is a sixteenth of the
// reader's size and at least one pixel, across the middle of the empty line
// that the pager gave the rule. The line is as wide as the book specifies where
// the book centers the rule with a width, and otherwise a quarter as wide as
// the block's lines, centered on them. In a row of a table laid out side by
// side, the cell's columns take the place of the block's lines. A rule that the
// book shows as space is that empty line and nothing more.
//
// Text that is underlined or struck through has its line where its face's font
// puts it (Lines()), as the fonts image records it (draw::FontImage::Lines()).
// Where the image records nothing for a line, the setting works the line out
// from the face: an underline a tenth of the face's size below the baseline,
// and a strike-through line at three fifths of its x-height, which is where all
// the presets' fonts put theirs, each one CSS pixel thick, a sixteenth of the
// size. The setting holds a line to at least one pixel and at most a quarter of
// the size thick, and to no further from the baseline than the size.
//
// The setting does not make up small capitals that the fonts image lacks (from
// the capitals of a smaller size), center a block that is narrower than its
// place, or reorder text read from right to left.
//
// Measuring a drop cap opens its font file on the font worker (the task that
// runs FreeType), or reads the image's outline of each of its characters, at
// most kMostDroppedGlyphs. For ordinary text, measuring a block or a run looks
// at each step and each number once, and each exact lookup scans at most
// draw::FontImage::kMostFaces records. Choose() scans the records once per size
// it looks for. Used by one task.

namespace bn::layout {

// What a gap of `thousandths` of `size` pixels costs the breaker: its square, in
// the unit that the setting measures text in, quarters of a pixel. At most the
// largest number 32 bits hold.
std::uint32_t GapCost(std::uint16_t thousandths, std::uint16_t size) noexcept;

// How a block's lines are aligned between its sides.
enum class LineAlign : std::uint8_t { kLeft = 0, kRight, kCentre, kJustified };

// Where a block's lines are placed on a page, in pixels.
struct BlockPlace {
  // The distance from the left edge of the page's text to where the first line
  // may begin, and to where each later line may begin; and how wide each may
  // be, as in BlockMeasures.
  std::uint16_t firstLeft = 0;
  std::uint16_t restLeft = 0;
  std::uint16_t firstWidth = 0;
  std::uint16_t restWidth = 0;
  LineAlign align = LineAlign::kLeft;

  // Pixels available to a picture within a table cell, after the indent.
  std::int32_t CellIndent(bool first) const noexcept;
  std::int32_t CellRoom(std::uint16_t room, bool first) const noexcept;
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
  // negative where it begins left of that edge; and how far it advances from
  // there.
  std::int32_t pen = 0;
  std::uint16_t advance = 0;
  // A picture's size, and where its top left corner goes: pixels right of the
  // pen and up from the baseline, as for a glyph (draw::Glyph).
  std::uint8_t width = 0;
  std::uint8_t height = 0;
  std::int8_t left = 0;
  std::int8_t top = 0;

  std::string_view Text() const noexcept { return {bytes.data(), size}; }
};

// The most markers before a block's first line: its item's, and those of the
// items around that item whose first block it also is (epub::OuterMarker).
inline constexpr std::size_t kMostMarkers = 1 + epub::kMostOuterMarkers;

// The line a rule is drawn as (Rule()), in pixels: from the left edge of
// the page's text, and down from the top of the rule's line.
struct RuleLine {
  std::uint16_t left = 0;
  std::uint16_t width = 0;
  std::uint16_t top = 0;
  std::uint8_t thickness = 0;
};

// A drop cap, as it is drawn: its letters, or its picture.
struct DroppedCapital {
  // How many of the block's first lines it stands beside; 0 if it is not
  // dropped. These are the lines that its size calls for, and one more for
  // each line that a tail below its foot reaches into.
  std::uint8_t lines = 0;
  // How much narrower those lines are, in pixels: the capital plus the gap
  // between it and them; and how wide the capital is, which for letters is how
  // far their ink extends from its left edge.
  std::uint16_t width = 0;
  std::uint16_t across = 0;
  // How far below the baseline of the block's first line it stands, in pixels:
  // where the letters' baseline is, or the picture's bottom edge. That is the
  // baseline of the last of the lines that its size calls for, which is not the
  // last line beside it where it has a tail.
  std::int32_t below = 0;

  // A picture: how high it is drawn, in pixels. 0 for letters.
  std::uint16_t down = 0;

  // Letters: `file` holds their face, size, and glyphs where they come from a
  // font file. Otherwise `file` has no glyphs, and `face` is their outline face
  // in the image, which the setting holds. `size` is in pixels per em for both.
  FileCapital file{};
  draw::OutlineFace face;
  draw::Fixed size = 0;
  // Their glyphs, none for a picture, and the pen position for each: pixels
  // right of where the ink begins, as a glyph's left is measured from its pen
  // (draw::LetterMeasures).
  std::uint8_t glyphs = 0;
  std::array<draw::OutlineGlyph, kMostDroppedGlyphs> glyph{};
  std::array<std::int16_t, kMostDroppedGlyphs> pen{};
};

// Extra regular faces for plain paragraphs. SizeFor rounds the block's
// thousandths of the body size once. A source can decline a scale with
// zero. For must cover the entire text, including substitutions, or return
// an invalid face. Keep one fixed selection per size through drawing.
class ParagraphFace {
 public:
  // Only advertise a range for a family the source can resize. ChooseBody
  // runs after the old styles have been forgotten and may repeat at the
  // same size. At a new size the source can reuse the old table storage.
  virtual BodyRange BodySizes(draw::FamilyId /*family*/) const noexcept { return {}; }
  virtual void ChooseBody(std::uint16_t /*pixels*/) noexcept {}
  virtual std::uint16_t SizeFor(std::uint16_t body, std::uint16_t scale) const noexcept;
  virtual draw::Face For(std::string_view text, std::uint16_t pixels) const noexcept = 0;

 protected:
  ~ParagraphFace() = default;
};

class FaceSetting final : public BlockSetting {
 public:
  bool HasOutlineFaces() const noexcept { return image_.OutlineFaces() != 0; }
  // The most sizes that text is laid out at.
  static constexpr std::size_t kMostSteps = 16;
  // The most faces a block is laid out in.
  static constexpr std::size_t kMostFaces = FaceMeasure::kMostStyles;
  // The height of a picture whose size nothing specifies, in pixels.
  static constexpr std::uint16_t kUnknownPicture = 100;

  // A sized face and the features and spacing that affect its measurement.
  // A positive rise moves text above the baseline, a negative one below.
  struct Which {
    draw::FaceId face;
    std::uint16_t size = 0;
    std::int16_t rise = 0;
    bool smallCapitals = false;    // Its lowercase letters drawn as its small capitals.
    bool oldstyleFigures = false;  // Its figures drawn as its old-style figures.
    // The space after each of its characters, in pixels, besides its advance.
    std::int16_t letterSpacing = 0;

    // The installed step stays available if a stretch needs fallback.
    std::uint16_t runSize = 0;
    std::uint32_t familyKey = 0;
    std::uint16_t Pixels() const noexcept { return runSize != 0 ? runSize : size; }
    bool operator==(const Which&) const noexcept = default;
  };

  // `image` is open, and `measure` is the measure that the pager's paragraph
  // setter uses. Both outlast this object, and nothing else sets the measure's
  // faces while this object is in use.
  // The optional family table follows draw::FontCatalog's order and lifetime.
  FaceSetting(draw::FontImage& image, FaceMeasure& measure, std::span<const std::uint8_t> families = {}) noexcept;

  // Accepts the reader's choices. Returns false if neither source has a regular
  // face in the chosen family at any size, and the setting then answers every
  // question as for a page with no faces. Forgets what it knew of faces.
  [[nodiscard]] bool Choose(const ReadingChoices& choices) noexcept;
  // Override the reading choices with a specific serif or sans family.
  // Choices() reports the applied class and family number.
  [[nodiscard]] bool Choose(const ReadingChoices& choices, draw::FamilyId family) noexcept;
  draw::FamilyId Family() const noexcept { return family_; }
  // The mixed control can choose different installed faces. Only the
  // file-backed reader has a stable identity beyond the image itself.
  std::optional<std::uint32_t> LayoutChecksum() const noexcept {
    auto* runs = measure_.RunFaces();
    const auto image = catalog_.LayoutChecksum();
    if (!runs || !image) {
      return image;
    }
    // The checksum does not cover the book's fonts, or the card's fonts for
    // Arabic, Devanagari, and Hebrew, so a saved page count could not show which
    // of them it was made with.
    if (measure_.Shaper() && measure_.Shaper()->Active()) {
      return std::nullopt;
    }
    if (!fileReading_ || runs->Unavailable() != 0) {
      return std::nullopt;
    }
    const auto scripts = measure_.Shaper() ? measure_.Shaper()->ScriptChecksum() : 0U;
    return runs->LayoutChecksum(*image ^ scripts);
  }
  const draw::FontCatalog& Catalog() const noexcept { return catalog_; }

  BodyRange BodySizes() const noexcept {
    if (auto* runs = measure_.RunFaces()) {
      return runs->BodySizes(family_);
    }
    return paragraph_ ? paragraph_->BodySizes(family_) : BodyRange{};
  }

  // Installed sizes (emergency fallback steps for file-backed reading), smallest first, and the effective body size.
  std::span<const std::uint16_t> Steps() const noexcept { return std::span(steps_).first(stepCount_); }
  std::uint16_t Size() const noexcept { return size_; }

  // The choices in use, with the role, width and size that Choose settled on.
  ReadingChoices Choices() const noexcept {
    ReadingChoices choices = choices_;
    choices.size = size_;
    return choices;
  }

  // Records that the image's faces were released: after this, no
  // number has a face.
  void Forget() noexcept;

  // Sets which hyphenator breaks the words of each language of the current
  // chapter. Until this is called, no language has one. Choose() leaves this
  // unchanged.
  void HyphenateIn(const ChapterHyphenators& hyphenators) noexcept { hyphenators_ = hyphenators; }
  const ChapterHyphenators& Hyphenators() const noexcept { return hyphenators_; }

  // The step for text whose target size is `blockSize` thousandths of the
  // reader's size, multiplied by `runSize` thousandths.
  std::uint16_t StepFor(std::uint16_t blockSize, std::uint16_t runSize) const noexcept;
  // The image's face for a run of a block, and how far the run stands from the
  // baseline; a face of size 0 if there are no steps.
  Which FaceFor(const epub::SegmentBlock& block, const epub::RunStyle& run) const noexcept;
  // How many pixels above the baseline a run of a block stands, as raised or
  // lowered text does; negative where it stands below the baseline.
  std::int16_t RiseOf(const epub::SegmentBlock& block, const epub::RunStyle& run) const noexcept;
  // How many pixels of space follow each character of a run of a block that is
  // laid out at `step`, besides its advance, within the limits that the reader
  // chose; negative where its characters stand closer together.
  std::int16_t LetterSpacingOf(const epub::SegmentBlock& block, const epub::RunStyle& run,
                               std::uint16_t step) const noexcept;
  // A length, rounded to the nearest pixel.
  std::int32_t Pixels(const epub::StyleLength& length) const noexcept;

  // Where a block's lines are placed; and how far below the top of one of its
  // lines the baseline is, in a line `lineHeight` high. Neither uses anything
  // of the image's faces but their metrics, and neither changes anything. The
  // lines of a block with a marker are moved in by the amount computed for the
  // marker of the block that MeasureBlock() measured last.
  BlockPlace PlaceOf(const epub::SegmentBlock& block) const noexcept;
  std::int16_t Baseline(const epub::SegmentBlock& block, std::uint16_t lineHeight,
                        std::size_t style = kMostFaces) const noexcept;

  // Measures a block's drop cap, and places its glyphs if it is of letters.
  // Returns false, with the capital beside no line, if it is not dropped. For
  // letters from the image, it holds their outline face, which the drawer reads.
  [[nodiscard]] bool Dropped(const epub::SegmentBlock& block, const Capital& capital, DroppedCapital& dropped) noexcept;

  // Draws a drop cap's glyphs from their font file into `picture`, one after
  // another, each in the format of a glyph's picture. Returns false if the file
  // or a glyph cannot be read, or if `picture` is too small.
  [[nodiscard]] bool PaintCapital(FileCapital& capital, std::span<std::uint8_t> picture) noexcept;

  // The markers before the first line of a block that is the first block of a
  // list item, and where each goes: the item's own, then those of the items
  // around it whose first block the block also is, from the nearest outward.
  // `style` is the measure's number for the block's own face, which the pager
  // gave the run whose style specifies nothing, and `besideCapital` is true
  // where the block's drop cap is dropped. Fills `markers` and returns how
  // many it filled, leaving out each marker that is none or not known: none
  // for a block whose record has no marker, or when there are no steps. It
  // assigns the measure no face, and measures the markers' text.
  std::size_t Markers(const epub::SegmentBlock& block, std::uint16_t style, bool besideCapital,
                      std::span<ListMarker, kMostMarkers> markers) noexcept;

  // The line that a rule is drawn as, in the rule's line, which is `lineHeight`
  // high and whose `left` and `room` are its ChapterLine's: in a row of a table
  // laid out side by side, where its cell's columns begin and how wide they
  // are, in the measure's unit; a room of 0 for a line in no such row. Returns
  // false, with no line, for a block that is not a rule, a rule that the book
  // shows as space, or a rule with no width. It does not use the image's faces.
  [[nodiscard]] bool Rule(const epub::SegmentBlock& block, std::uint16_t lineHeight, std::uint16_t left,
                          std::uint16_t room, RuleLine& rule) const noexcept;

  // Where text in `style`, a number that MeasureRun() gave, has its underline
  // and its strike-through line: the top of each, in pixels above the text's
  // baseline, and its thickness. Both are 0 thick for a style with no face. It
  // queries the image only for the style's face.
  draw::FaceLines Lines(std::uint16_t style) const noexcept;

  // A line of text that belongs to no book, such as a menu's, in a face of the
  // image that the caller names: the measure's number for the face, how high
  // the line is, and how far its baseline is below its top, both as the face
  // has them.
  struct FaceLine {
    std::uint16_t style = 0;
    std::uint16_t lineHeight = 1;
    std::int16_t baseline = 0;
  };
  // Use the nearest size available in this family, independently of the
  // book's steps. Fall back to the reader's family if no style applies,
  // then to unstyled book text if the image cannot hold the face.
  FaceLine LineIn(draw::FamilyId family, std::uint8_t style, std::uint16_t size) noexcept;

  // Attach before Choose() for a scalable source, otherwise before layout.
  // The source outlives this setting.
  void UseParagraphFace(ParagraphFace& face) noexcept {
    Forget();
    paragraph_ = &face;
  }
  bool WantsParagraph(const epub::SegmentBlock& block) const noexcept override;
  bool MeasureParagraph(const epub::SegmentBlock& block, std::string_view text, std::uint16_t& style,
                        BlockMeasures& measures) noexcept override;
  void MeasureBlock(const epub::SegmentBlock& block, BlockMeasures& measures) noexcept override;
  // The tables used for line breaking may have been evicted before placement.
  void Prefetch(std::string_view text, std::uint16_t style) noexcept { measure_.Prefetch(text, style); }
  void MeasureRun(const epub::SegmentBlock& block, const epub::RunStyle& run, RunMeasures& measures) noexcept override;
  void MeasureDropped(const epub::SegmentBlock& block, const Capital& capital,
                      DroppedMeasures& measures) noexcept override;
  PictureMeasures MeasurePicture(const epub::SegmentBlock& block, const DeclaredPicture& picture) noexcept override;
  InlinePicture MeasureInline(const epub::SegmentBlock& block, const DeclaredPicture& picture,
                              std::uint16_t style) noexcept override;

  // How many times the setting has assigned a number a face; and how many runs
  // it laid out in their block's own face, because every number already had a
  // face in the block, or because it could not hold their face.
  std::uint32_t FacesSet() const noexcept { return facesSet_; }
  std::uint32_t RunsGivenUp() const noexcept { return runsGivenUp_; }
  std::uint32_t RunsNotHeld() const noexcept {
    return runsNotHeld_ + (fileReading_ ? measure_.RunFaces()->Unavailable() : 0U);
  }

 private:
  // One of the measure's numbers.
  struct Number {
    bool has = false;        // It has a face,
    bool paragraph = false;  // Distinguish the extra face at an installed size.
    Which which;             // which is this one;
    bool taken = false;      // a run of the current block has taken it;
    std::uint32_t used = 0;  // and when it was last taken.
  };

  // Round the product once. A zero result delegates to the installed step.
  std::uint16_t RunSize(draw::FaceId id, std::uint16_t block, std::uint16_t run) const noexcept;
  std::uint16_t BlockSize(std::uint16_t scale) const noexcept;
  // How a block's lines are aligned, as PlaceOf() reports it.
  LineAlign AlignOf(const epub::SegmentBlock& block) const noexcept;

  // How wide a block's lines may be and where they may begin, in pixels.
  struct Sides {
    std::int64_t firstLeft = 0;
    std::int64_t restLeft = 0;
    std::int64_t first = 0;
    std::int64_t rest = 0;
  };
  // A block's sides, with the lines of a block with a marker moved in by
  // itemIn_; or with the start side `out` pixels further out before the
  // margins are held, which is where an outer item's start side is.
  Sides SidesOf(const epub::BlockStyle& said, std::int64_t out = 0) const noexcept;
  // The shape and the text of the marker `kind` (an epub::StyleMarker, as its
  // number) of the item numbered `number`, in the measure's number `style`,
  // with its pen at 0. Returns false, with no marker, for a marker that is
  // none or not known.
  bool Shape(std::uint8_t kind, std::uint32_t number, std::uint16_t style, ListMarker& marker) noexcept;
  // How far the lines of a block are to be moved in for its marker to stay
  // within the page's margin, in pixels: 0 for a block with no marker. Assigns
  // the block's own face its number.
  std::uint16_t ItemIn(const epub::SegmentBlock& block) noexcept;
  // How tall the capitals of the reader's family are at `step`, in 26.6 pixels,
  // or 0 if its font file cannot be read. Keeps the last answer, because the
  // pager and the drawer both ask, and without it each call would open the file.
  std::uint32_t FileCapHeight(std::uint16_t step) noexcept;
  // The parts of Dropped() that differ between letters and a picture. Each
  // sizes the capital, whose `lines` and `below` are those that its size calls
  // for, beside a block whose text is laid out at `step` in lines `lineHeight`
  // apart, and returns how wide it is, or 0 if it cannot be dropped.
  // DropLetters() places the glyphs and adds the lines that a tail reaches
  // into; DropPicture() sets the picture's height.
  std::int64_t DropLetters(const epub::SegmentBlock& block, const Capital& capital, std::uint16_t step,
                           std::uint16_t lineHeight, DroppedCapital& dropped) noexcept;
  std::int64_t DropPicture(const DeclaredPicture& picture, std::uint16_t step, DroppedCapital& dropped) noexcept;
  // How high a block's lines are, in pixels, and a pixel at the least.
  std::uint16_t LineHeightOf(const epub::BlockStyle& said) const noexcept;
  // The approximate width of a character at the reader's size, in the
  // measure's unit, which the pager measures a table's columns in. It is the
  // same for every block, whatever the block's size, so that the rows of a
  // table have the same columns. The setting works it out at the first block in
  // a cell after Choose(), which holds the face, and keeps it when the image's
  // faces are released.
  std::uint16_t CharacterWidth() noexcept;

  // The step nearest a size in thousandths of a pixel; 0 with no steps.
  std::uint16_t NearestStep(std::uint64_t wanted) const noexcept;
  // The number that has `which`, or kMostFaces.
  std::size_t NumberOf(const Which& which, bool paragraph = false) const noexcept;
  // Assigns `which` a number that no run of the current block has taken, holds
  // its face and sets it in the measure. Returns the number, or kMostFaces if
  // there is no number to assign (`full`) or the face cannot be held.
  std::size_t Give(const Which& which, bool& full, const draw::Face* supplied = nullptr) noexcept;
  std::uint16_t Take(std::size_t number) noexcept;
  // The number for runs that cannot have their own face.
  std::uint16_t OwnNumber(const epub::SegmentBlock& block) noexcept;

  void SetHyphenCosts(const epub::SegmentBlock& block, std::uint16_t step, BlockMeasures& measures) const noexcept;
  ParagraphFace* paragraph_ = nullptr;
  draw::FontImage& image_;
  draw::FontCatalog catalog_;
  draw::FamilyId family_;
  FaceMeasure& measure_;
  ReadingChoices choices_;
  std::array<std::uint16_t, kMostSteps> steps_{};
  std::size_t stepCount_ = 0;
  bool fileReading_ = false;
  std::uint16_t capStep_ = 0;
  std::uint32_t capHeight_ = 0;
  std::uint16_t size_ = 0;
  std::array<Number, kMostFaces> numbers_{};
  // How far the lines of the block that MeasureBlock() measured last are moved
  // in for its marker.
  std::uint16_t itemIn_ = 0;
  // CharacterWidth(), or 0 until a block in a cell needs it.
  std::uint16_t characterWidth_ = 0;
  ChapterHyphenators hyphenators_;
  std::uint32_t clock_ = 0;
  std::uint32_t facesSet_ = 0;
  std::uint32_t runsGivenUp_ = 0;
  std::uint32_t runsNotHeld_ = 0;
};

}  // namespace bn::layout
