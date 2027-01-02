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

namespace bn::layout {

// Returns what the line breaker charges for a gap at the end of a line: the
// square of the gap, in the unit of FaceMeasure. The gap is `thousandths`
// thousandths of `size` pixels.
std::uint32_t GapCost(std::uint16_t thousandths, std::uint16_t size) noexcept;

// How a block's lines are aligned.
enum class LineAlign : std::uint8_t { kLeft = 0, kRight, kCentre, kJustified };

// The position of a block's lines on a page, in pixels.
struct BlockPlace {
  // The left edge and the width of the first line, and of every later line. The
  // edge is measured from the left edge of the page's text.
  std::uint16_t firstLeft = 0;
  std::uint16_t restLeft = 0;
  std::uint16_t firstWidth = 0;
  std::uint16_t restWidth = 0;
  LineAlign align = LineAlign::kLeft;

  // For a line in a row of a table laid out side by side: CellIndent() returns
  // its indent, and CellRoom() returns the width that is left for a picture.
  // `first` is whether it is the block's first line, and `room` is
  // ChapterLine::room.
  std::int32_t CellIndent(bool first) const noexcept;
  std::int32_t CellRoom(std::uint16_t room, bool first) const noexcept;
};

// The marker of a list item, and where to draw it.
struct ListMarker {
  // Whether to draw `shape` (draw::PaintMarker()), and not the text.
  bool picture = false;
  draw::MarkerShape shape = draw::MarkerShape::kDisc;
  // Its text (MarkerText()), and the text's style number.
  std::array<char, kMostMarkerBytes> bytes{};
  std::uint8_t size = 0;
  std::uint16_t style = 0;
  // The pen's start, in pixels from the left edge of the page's text, and its
  // advance. `pen` is negative if the marker begins in the margin.
  std::int32_t pen = 0;
  std::uint16_t advance = 0;
  // The size of the shape, and its top left corner relative to the pen and the
  // baseline, as in draw::Glyph.
  std::uint8_t width = 0;
  std::uint8_t height = 0;
  std::int8_t left = 0;
  std::int8_t top = 0;

  std::string_view Text() const noexcept { return {bytes.data(), size}; }
};

// The most markers before a block's first line: the marker of its item, and
// those of the items around it that begin with the same block
// (epub::OuterMarker).
inline constexpr std::size_t kMostMarkers = 1 + epub::kMostOuterMarkers;

// The line that shows a rule, in pixels from the left edge of the page's text
// and from the top of the rule's empty line.
struct RuleLine {
  std::uint16_t left = 0;
  std::uint16_t width = 0;
  std::uint16_t top = 0;
  std::uint8_t thickness = 0;
};

// A drop cap, which is either letters or a picture, and where to draw it.
struct DroppedCapital {
  // The number of the block's lines that are beside the capital, or 0 if the
  // capital belongs in its line. It includes the lines that a tail below the
  // capital's baseline would touch.
  std::uint8_t lines = 0;
  // `width` is how much narrower those lines are, and `across` is the width of
  // the capital, both in pixels. The difference is the gap between the capital
  // and the lines. For letters, `across` is the width of their ink.
  std::uint16_t width = 0;
  std::uint16_t across = 0;
  // The distance, in pixels, from the baseline of the block's first line down
  // to the baseline of the letters, or to the bottom edge of the picture.
  std::int32_t below = 0;

  // The height of a picture, in pixels. 0 for letters.
  std::uint16_t down = 0;

  // Letters from a font file are in `file`. For letters from the fonts image,
  // `file` has no glyphs, and `face` is their outline face, which the image
  // holds. `size` is in pixels per em for both.
  FileCapital file{};
  draw::OutlineFace face;
  draw::Fixed size = 0;
  // The number of glyphs (0 for a picture), the glyphs in the image, and the
  // position at which to draw each. `pen` is in pixels from the left edge of the
  // capital's ink, and `up` is in pixels above its baseline. `up` is 0 except
  // for a combining mark that the setting moved up or down onto its letter.
  std::uint8_t glyphs = 0;
  std::array<draw::OutlineGlyph, kMostDroppedGlyphs> glyph{};
  std::array<std::int16_t, kMostDroppedGlyphs> pen{};
  std::array<std::int16_t, kMostDroppedGlyphs> up{};
};

// Supplies a regular face for whole paragraphs of plain text, in place of the
// bitmap face of the reader's typeface. Trials of fonts implement it
// (trials/font_sizes.h).
class ParagraphFace {
 public:
  // BodySizes() returns the sizes that the reader can choose for a family. If
  // the range is valid, FaceSetting::Choose() calls ChooseBody() with the
  // chosen size. During that call, no style uses a face of this object, so the
  // object may replace its tables.
  virtual BodyRange BodySizes(draw::FamilyId /*family*/) const noexcept { return {}; }
  virtual void ChooseBody(std::uint16_t /*pixels*/) noexcept {}
  // Returns the size for a block whose text has `scale` thousandths of the size
  // `body`, or 0 if this object has no face for the block.
  virtual std::uint16_t SizeFor(std::uint16_t body, std::uint16_t scale) const noexcept;
  // Returns a held face with all the glyphs of `text`, including its ligatures,
  // or an invalid face. When the page drawer draws `text`, For() must return
  // the same face as for the layout.
  virtual draw::Face For(std::string_view text, std::uint16_t pixels) const noexcept = 0;

 protected:
  ~ParagraphFace() = default;
};

// Tells the pager and the page drawer how the blocks of a chapter look in real
// fonts: the face of each run, and the size and position of lines, pictures,
// drop caps, list markers, and rules. It combines the book's styles with the
// reader's choices and with the limits of a small page. docs/face-setting.md
// has the rules.
//
// Call Choose() first, HyphenateIn() for each chapter, and then the functions
// of BlockSetting in the order that layout/block_setting.h describes.
//
// The setting assigns the faces to the style numbers of a FaceMeasure. The
// number of a face is valid until MeasureBlock() begins another block. To get
// the same faces again, for example to draw a page, make the same calls from
// the start of the block.
//
// The setting makes the fonts image hold faces, and never releases them. Call
// Forget() after releasing the image's faces (draw::FontImage::ReleaseFaces()).
//
// It allocates no memory. Used by one task.
class FaceSetting final : public BlockSetting {
 public:
  // Returns whether the fonts image has outlines for drop caps.
  bool HasOutlineFaces() const noexcept { return image_.OutlineFaces() != 0; }
  // The most sizes of bitmap faces that it uses, from the smallest up.
  static constexpr std::size_t kMostSteps = 16;
  // The most faces in a block.
  static constexpr std::size_t kMostFaces = FaceMeasure::kMostStyles;
  // The height, in pixels, of a picture for which neither the book nor the
  // chapter has a size.
  static constexpr std::uint16_t kUnknownPicture = 100;

  // Everything that decides a run's glyphs and their positions. Runs for which
  // this is equal share a style number.
  struct Which {
    draw::FaceId face;
    std::uint16_t size = 0;  // The size of the bitmap face, in pixels.
    std::int16_t rise = 0;   // RiseOf().
    bool smallCapitals = false;
    bool oldstyleFigures = false;
    std::int16_t letterSpacing = 0;  // LetterSpacingOf().

    // The size in the font file, or 0 if the run has only the bitmap face.
    std::uint16_t runSize = 0;
    std::uint32_t familyKey = 0;  // BookShaper::Select(), or 0.
    std::uint16_t Pixels() const noexcept { return runSize != 0 ? runSize : size; }
    bool operator==(const Which&) const noexcept = default;
  };

  // `image` must be open, and `measure` must be the one with which the pager's
  // paragraph setter measures text. Both must outlast this object, and no other
  // code may set the measure's faces. `families` is the optional table of
  // draw::FontCatalog.
  FaceSetting(draw::FontImage& image, FaceMeasure& measure, std::span<const std::uint8_t> families = {}) noexcept;

  // Applies the reader's choices, and calls Forget(). Returns false if neither
  // the font files nor the image have the chosen typeface. Text then has no
  // faces.
  [[nodiscard]] bool Choose(const ReadingChoices& choices) noexcept;
  // The same, but with `family` in place of the typeface in `choices`.
  [[nodiscard]] bool Choose(const ReadingChoices& choices, draw::FamilyId family) noexcept;
  draw::FamilyId Family() const noexcept { return family_; }
  // Returns a checksum of everything in the fonts that affects the layout, for
  // a saved page count (docs/pagination-key.md). Returns nothing if the
  // checksum would not cover everything, for example because a font could not
  // be read.
  std::optional<std::uint32_t> LayoutChecksum() const noexcept {
    auto* runs = measure_.RunFaces();
    const auto image = catalog_.LayoutChecksum();
    if (!runs || !image) {
      return image;
    }
    // The checksum does not cover the book's fonts, or the card's fonts for
    // Arabic, Devanagari, and Hebrew. It would stay the same if those fonts
    // changed, and a saved page count would then be wrong.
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

  // Returns the sizes that the reader can choose for the current typeface. The
  // range is not valid if Steps() are the only sizes.
  BodyRange BodySizes() const noexcept {
    if (auto* runs = measure_.RunFaces()) {
      return runs->BodySizes(family_);
    }
    return paragraph_ ? paragraph_->BodySizes(family_) : BodyRange{};
  }

  // Returns the sizes of the typeface's bitmap faces, from the smallest up.
  // With font files, they are the sizes of the emergency face.
  std::span<const std::uint16_t> Steps() const noexcept { return std::span(steps_).first(stepCount_); }
  // Returns the reader's size, as Choose() applied it.
  std::uint16_t Size() const noexcept { return size_; }

  // Returns the choices in use, with the typeface, the size, and the page width
  // that Choose() applied.
  ReadingChoices Choices() const noexcept {
    ReadingChoices choices = choices_;
    choices.size = size_;
    return choices;
  }

  // Removes the faces from all style numbers. Call this after releasing the
  // image's faces.
  void Forget() noexcept;

  // Sets the hyphenators for the languages of a chapter. Without them, the
  // setting hyphenates no text. Choose() does not change them.
  void HyphenateIn(const ChapterHyphenators& hyphenators) noexcept { hyphenators_ = hyphenators; }
  const ChapterHyphenators& Hyphenators() const noexcept { return hyphenators_; }

  // Returns the step nearest to the product of the reader's size, `blockSize`,
  // and `runSize`. The last two are in thousandths.
  std::uint16_t StepFor(std::uint16_t blockSize, std::uint16_t runSize) const noexcept;
  // Returns the face for a run of a block. Its size is 0 if there is none.
  Which FaceFor(const epub::SegmentBlock& block, const epub::RunStyle& run) const noexcept;
  // Returns how far a run is raised above the baseline, in pixels. Negative for
  // lowered text.
  std::int16_t RiseOf(const epub::SegmentBlock& block, const epub::RunStyle& run) const noexcept;
  // Returns the space to add after each character of a run whose text has the
  // size `step`, in pixels and within the reader's limits. Negative if the book
  // moves the characters closer together.
  std::int16_t LetterSpacingOf(const epub::SegmentBlock& block, const epub::RunStyle& run,
                               std::uint16_t step) const noexcept;
  // Returns a length in pixels, rounded.
  std::int32_t Pixels(const epub::StyleLength& length) const noexcept;

  // Returns where a block's lines go. For a block with a list marker, call it
  // only if MeasureBlock() measured that block last, because its result
  // includes how far the marker moves the lines in.
  BlockPlace PlaceOf(const epub::SegmentBlock& block) const noexcept;
  // Returns the distance from the top of a line that is `lineHeight` high to
  // its baseline. Pass `style` only for a paragraph in the face of a
  // ParagraphFace.
  std::int16_t Baseline(const epub::SegmentBlock& block, std::uint16_t lineHeight,
                        std::size_t style = kMostFaces) const noexcept;

  // Measures a block's drop cap, and places its letters. Returns false if the
  // capital belongs in its line. It assigns no style numbers.
  [[nodiscard]] bool Dropped(const epub::SegmentBlock& block, const Capital& capital, DroppedCapital& dropped) noexcept;

  // Draws the letters of DroppedCapital::file into `picture`, one glyph bitmap
  // after another. Returns false if it cannot read the font file, or if
  // `picture` is too small.
  [[nodiscard]] bool PaintCapital(FileCapital& capital, std::span<std::uint8_t> picture) noexcept;

  // Writes the list markers before a block's first line to `markers`, from the
  // innermost item outward, and returns how many there are. `style` is the
  // style number of the block's own face, which MeasureRun() returns for an
  // empty style. `besideCapital` is whether the block has a drop cap that
  // Dropped() accepted.
  std::size_t Markers(const epub::SegmentBlock& block, std::uint16_t style, bool besideCapital,
                      std::span<ListMarker, kMostMarkers> markers) noexcept;

  // Writes to `rule` the line that shows a rule. `lineHeight`, `left`, and
  // `room` are those of the rule's ChapterLine. Returns false if there is
  // nothing to draw, because the block is not a rule, the book shows the rule
  // as space, or the line would have no width.
  [[nodiscard]] bool Rule(const epub::SegmentBlock& block, std::uint16_t lineHeight, std::uint16_t left,
                          std::uint16_t room, RuleLine& rule) const noexcept;

  // Returns where to draw the underline and the strike-through of text in
  // `style`, a style number from MeasureRun(). Both have no thickness if the
  // style has no face.
  draw::FaceLines Lines(std::uint16_t style) const noexcept;

  // The style number, the height, and the baseline of a line of text on a
  // screen, such as a menu. The baseline is measured from the top of the line.
  struct FaceLine {
    std::uint16_t style = 0;
    std::uint16_t lineHeight = 1;
    std::int16_t baseline = 0;
  };
  // Returns the line for text on a screen, in the bitmap face of `family` whose
  // size is nearest to `size`. Uses the reader's typeface if the image does not
  // have `family`, and the face of ordinary book text if it cannot hold the
  // face. This call ends the block that MeasureBlock() began.
  FaceLine LineIn(draw::FamilyId family, std::uint8_t style, std::uint16_t size) noexcept;

  // Uses `face` for paragraphs of plain text. It must outlast this object. Call
  // this before Choose(), which reads the face's BodySizes().
  void UseParagraphFace(ParagraphFace& face) noexcept {
    Forget();
    paragraph_ = &face;
  }
  bool WantsParagraph(const epub::SegmentBlock& block) const noexcept override;
  bool MeasureParagraph(const epub::SegmentBlock& block, std::string_view text, std::uint16_t& style,
                        BlockMeasures& measures) noexcept override;
  void MeasureBlock(const epub::SegmentBlock& block, BlockMeasures& measures) noexcept override;
  // Lets the font files' source measure the glyphs of `text` together. Call
  // this before drawing `text`, because the source may have replaced the
  // measurements that it made for the layout.
  void Prefetch(std::string_view text, std::uint16_t style) noexcept { measure_.Prefetch(text, style); }
  void MeasureRun(const epub::SegmentBlock& block, const epub::RunStyle& run, RunMeasures& measures) noexcept override;
  void MeasureDropped(const epub::SegmentBlock& block, const Capital& capital,
                      DroppedMeasures& measures) noexcept override;
  PictureMeasures MeasurePicture(const epub::SegmentBlock& block, const DeclaredPicture& picture) noexcept override;
  InlinePicture MeasureInline(const epub::SegmentBlock& block, const DeclaredPicture& picture,
                              std::uint16_t style) noexcept override;
  // Returns the number of calls of MeasureBlock(), LineIn(), and Forget().
  std::uint32_t Uses() const noexcept override { return uses_; }

  // Counts for diagnostics. FacesSet() counts how often the setting assigned a
  // face to a number. The others count the runs that did not get their own
  // face: RunsGivenUp() because their block has too many faces, and
  // RunsNotHeld() because the setting could not read the face.
  std::uint32_t FacesSet() const noexcept { return facesSet_; }
  std::uint32_t RunsGivenUp() const noexcept { return runsGivenUp_; }
  std::uint32_t RunsNotHeld() const noexcept {
    return runsNotHeld_ + (fileReading_ ? measure_.RunFaces()->Unavailable() : 0U);
  }

 private:
  // A style number of the measure, and its face.
  struct Number {
    bool has = false;        // Whether it has a face.
    bool paragraph = false;  // Whether the face is from paragraph_.
    Which which;
    bool taken = false;      // Whether the current block uses it.
    std::uint32_t used = 0;  // The value of clock_ at its last use.
  };

  // Returns the size in the font file for a run with the relative sizes `block`
  // and `run`, or 0 if the run uses a bitmap face.
  std::uint16_t RunSize(draw::FaceId id, std::uint16_t block, std::uint16_t run) const noexcept;
  // Returns the size of the text of a block with the relative size `scale`.
  std::uint16_t BlockSize(std::uint16_t scale) const noexcept;
  LineAlign AlignOf(const epub::SegmentBlock& block) const noexcept;

  // The left edges and the widths of a block's lines, as in BlockPlace.
  struct Sides {
    std::int64_t firstLeft = 0;
    std::int64_t restLeft = 0;
    std::int64_t first = 0;
    std::int64_t rest = 0;
  };
  // Returns a block's sides. Lines of a block with a marker move in by itemIn_.
  // Subtracts `out` from the start margin before it applies the limits. Pass
  // the offset of an outer list item as `out` to get the sides of that item.
  Sides SidesOf(const epub::BlockStyle& said, std::int64_t out = 0) const noexcept;
  // Writes to `marker` everything but the pen position, for the marker `kind`
  // (an epub::StyleMarker) of item `number`. Returns false if there is no such
  // marker.
  bool Shape(std::uint8_t kind, std::uint32_t number, std::uint16_t style, ListMarker& marker) noexcept;
  // Returns how many pixels a block's lines must move in, so that its markers
  // fit in the page's margin. Assigns a number to the block's own face.
  std::uint16_t ItemIn(const epub::SegmentBlock& block) noexcept;
  // Returns the height of the reader's typeface's capitals at `step`, in 64ths
  // of a pixel, or 0 if it cannot read the font file. It caches the last
  // result, because the pager and the page drawer both need it, and the font
  // worker would open the file for each request.
  std::uint32_t FileCapHeight(std::uint16_t step) noexcept;
  // The parts of Dropped() that differ between letters and a picture. Dropped()
  // has already set `lines` and `below`. `step` is the size of the block's
  // text. Each returns the width of the capital, or 0 if it cannot be dropped.
  // DropLetters() places the glyphs, and adds the lines that a tail would touch
  // to `lines`. DropPicture() sets the picture's height.
  std::int64_t DropLetters(const epub::SegmentBlock& block, const Capital& capital, std::uint16_t step,
                           std::uint16_t lineHeight, DroppedCapital& dropped) noexcept;
  std::int64_t DropPicture(const DeclaredPicture& picture, std::uint16_t step, DroppedCapital& dropped) noexcept;
  // Returns the height of a block's lines, in pixels, at least 1.
  std::uint16_t LineHeightOf(const epub::BlockStyle& said) const noexcept;
  // Returns the average width of a letter at the reader's size, in the
  // measure's unit, for BlockMeasures::characterWidth. It computes the width
  // once after each Choose(), so that the width does not depend on which faces
  // the image holds.
  std::uint16_t CharacterWidth() noexcept;

  // Returns the step nearest to a size in thousandths of a pixel, or 0 if there
  // are no steps.
  std::uint16_t NearestStep(std::uint64_t wanted) const noexcept;
  // Returns the number whose face is `which`, or kMostFaces.
  std::size_t NumberOf(const Which& which, bool paragraph = false) const noexcept;
  // Assigns `which` to a number that the current block does not use, holds its
  // face, and passes it to the measure. Returns the number, or kMostFaces if
  // the block uses every number (then `full` is true) or the image cannot hold
  // the face. `supplied` is a face from paragraph_.
  std::size_t Give(const Which& which, bool& full, const draw::Face* supplied = nullptr) noexcept;
  // Marks a number as used by the current block, and returns it.
  std::uint16_t Take(std::size_t number) noexcept;
  // Returns the number of the block's own face, for unstyled text and for runs
  // that cannot have their own face.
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
  bool fileReading_ = false;  // Whether text comes from font files, and the steps are the emergency face's.
  // FileCapHeight()'s last result, and its size.
  std::uint16_t capStep_ = 0;
  std::uint32_t capHeight_ = 0;
  std::uint16_t size_ = 0;
  std::array<Number, kMostFaces> numbers_{};
  // ItemIn() for the block that MeasureBlock() measured last.
  std::uint16_t itemIn_ = 0;
  // CharacterWidth()'s result, or 0 if it has not computed it.
  std::uint16_t characterWidth_ = 0;
  ChapterHyphenators hyphenators_;
  std::uint32_t clock_ = 0;
  std::uint32_t facesSet_ = 0;
  std::uint32_t runsGivenUp_ = 0;
  std::uint32_t runsNotHeld_ = 0;
  std::uint32_t uses_ = 0;
};

}  // namespace bn::layout
