#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>

#include "core/clock.h"
#include "core/trace_stream.h"
#include "draw/font.h"
#include "draw/letter.h"
#include "epub/segment.h"
#include "layout/chapter_pager.h"
#include "layout/face_measure.h"
#include "layout/face_setting.h"
#include "layout/line_placer.h"
#include "reader/glyph_panel.h"
#include "reader/page_pictures.h"

namespace bn::reader {

// Draws a page of a book's chapter for the book viewer (reader/book_viewer.h):
// the lines the chapter pager chose for the page (layout/chapter_pager.h) in,
// and their glyphs, capitals, markers, rules, lines under text and pictures
// placed in a glyph panel (reader/glyph_panel.h) out.
//
// The pager says which lines are on a page and not their text, so the blocks
// the lines are of are read again from the chapter, the first by the
// chapter's index and the rest on from it, each asked of the setting in the
// order the pager asked, and each line's glyphs placed (layout/line_placer.h)
// where the block's place and the line's top put them, as far in from each
// edge of the panel as the margin it is given.
//
// A capital that the pager set beside the block's first lines is drawn
// beside them, as the setting says it comes to (layout::FaceSetting::
// Dropped()): its characters are gathered from the block's text as the
// pager gathered them (layout::CapitalGatherer), its picture filled from its
// outline a strip of rows a step (draw::LetterPainter), into the bytes the
// page has for its own pictures (Target::own), and placed with the page's
// glyphs; and the lines beside it begin as far on as it is wide, or, in a
// block read from right to left, end that far short. A line of log text
// says what each came to and how long filling it took. A letter for which
// there is no room left is not drawn, and Left() counts it.
//
// The marker before an item of a list is placed with the item's first line,
// where that is on the page, as the setting says it comes to (layout::
// FaceSetting::Marker()): its text with the line's glyphs, on its baseline,
// or the picture of a circle or a square (draw::PaintMarker()) made in the
// page's bytes for its own pictures, which a marker for which there is no
// room left is not drawn for, and Left() counts it. The setting has been
// told the margin (layout::ReadingChoices::pageMargin), so that a marker
// reaches into it as far as the panel's edge and no further: the lines of an
// item whose marker would reach further are moved in by what it lacks.
//
// A rule that the book shows as a line has its line drawn in the rule's
// empty line, as the setting says it comes to (layout::FaceSetting::Rule(),
// in its cell's columns in a row of a table set side by side). A rule the
// book shows as space is its empty line.
//
// Text the book underlines, or strikes through, has its line drawn under or
// through it, where the setting says the face of its text puts one
// (layout::FaceSetting::Lines()): a line of the page's text has one line of
// each kind for each stretch of it that is so, from the stretch's first
// glyph to the end of its last, with the spaces between its words and what
// they are spread by, and nothing past its last glyph; at the height its
// first text gives it, and as thick, the line's baseline raised or lowered
// as that text is. The placer tells where its text goes (layout::LinePlacer
// and its marks).
//
// The lines of rules and of text are strips all ink, made in the same bytes
// as the letters and the markers: one picture of a page's thickest, 255
// pixels wide, which any of them is a part of, placed along each as many
// times as it takes. A line for which there is no room left there is not
// drawn, and Left() counts it.
//
// A block that is a picture has its picture drawn in its line, as high as
// the line and as wide as that makes it, kept within the line's width, and
// placed across as the block's lines stand: it is added to the page's
// pictures (reader/page_pictures.h), which are made the size they are shown
// before the page is shown, and placed in the panel as a box their rows
// fill. One whose size the chapter does not know, or that the page has no
// room for, is not placed, and Left() counts it.
//
// What it does not draw yet: a picture among the words of a line, whose
// place is left empty but for the mark a face has for a character it lacks;
// a drawing, which is left empty; and the line under or through a dropped
// capital.
//
// Nothing here waits. Step() does a piece of the drawing and returns: it
// goes to a block by the chapter's index, or reads a piece of the chapter;
// gives the placer kFeedBytes of a block's text at the most; or fills a
// strip of a capital's picture. A chapter that cannot be read again ends the
// drawing, and the page is shown as far as it was drawn, which a line of log
// text says.
//
// The painter's memory is taken from the heap at Start(): about 12 KB.
class PageDrawer final : private layout::GlyphSink {
 public:
  // Bytes of a block's text given to the placer at a step.
  static constexpr std::size_t kFeedBytes = 512;
  // The widest a letter's picture is, which the painter works for.
  static constexpr std::size_t kWidestLetter = 255;

  // Where a page is drawn: the list of its glyphs; the bytes its pictures
  // that are no glyph of the image are made in (capitals, markers, strips of
  // ink), which the panel places them from (GlyphPanel::UseOwnPictures());
  // and the page's pictures, whose rows the panel is given. Each has to stay
  // as it is until the panel has shown the page, or let it go.
  struct Target {
    GlyphPanel& panel;
    std::span<std::uint8_t> own;
    PagePictures& pictures;
  };

  // What of the page was not drawn, for want of room, or not placed.
  struct LeftOut {
    std::size_t letters = 0;   // Glyphs of dropped capitals.
    std::size_t markers = 0;   // Markers drawn as pictures.
    std::size_t rules = 0;     // Rules' lines.
    std::size_t lines = 0;     // Lines under or through text.
    std::size_t pictures = 0;  // Pictures standing by themselves.
  };

  // `setting` sets the blocks as the reader chose, in the faces `measure`
  // measures; both have to outlast the drawer.
  PageDrawer(core::Clock& clock, core::TraceStream& stream, layout::FaceSetting& setting,
             layout::FaceMeasure& measure) noexcept;
  ~PageDrawer();
  PageDrawer(const PageDrawer&) = delete;
  PageDrawer& operator=(const PageDrawer&) = delete;

  // Takes the painter's memory from the heap. False if there is not the
  // memory, and then nothing is to be drawn.
  bool Start() noexcept;
  // Gives it back: nothing is to be drawn until Start() again.
  void Stop() noexcept;

  // Begins drawing the page of the chapter `reader` has open whose lines are
  // `lines`, into `target`, which is cleared first: the page's text is
  // `margin` in from each edge of the panel, and `height` high. `chapter` is
  // which chapter it is, counted from 0, for a line of log text. `reader`,
  // `lines` and `target` have to stay as they are until the page is drawn.
  void Begin(epub::SegmentReader& reader, std::size_t chapter, std::span<const layout::ChapterLine> lines,
             const Target& target, std::uint16_t margin, std::uint16_t height) noexcept;
  // One step of drawing. True when the page's glyphs are all placed and its
  // pictures added, or the chapter could not be read again.
  bool Step() noexcept;

  // Of the page last drawn: whether where its first block began in the
  // chapter's source document was found, which its place is saved with, and
  // where; and what of it was not drawn.
  bool SourceKnown() const noexcept { return sourceKnown_; }
  std::uint32_t Source() const noexcept { return source_; }
  const LeftOut& Left() const noexcept { return left_; }

 private:
  // How far drawing the block of the next line has got.
  enum class Draw : std::uint8_t {
    kGo,         // The block is to be gone to:
    kFinding,    // it is being looked for in the index,
    kPassHead,   // or a block before it is being read through.
    kPassItems,  //
    kHead,       // Its head is to be read.
    kItems,      // Its items are being read.
    kText,       // Text of it is being given to the placer.
    kLetter,     // Its dropped capital's picture is being filled.
  };

  // The marks text is given to the placer with.
  static constexpr std::uint8_t kUnderlined = 1;
  static constexpr std::uint8_t kStruck = 2;
  // A stretch of the line being placed that is underlined, or struck
  // through: where it begins, where its last glyph ends, where it ends with
  // the spaces after that, and the style and the rise of its first text.
  struct TextLine {
    bool open = false;
    std::int32_t from = 0;
    std::int32_t to = 0;
    std::int32_t spaced = 0;
    std::uint16_t style = 0;
    std::int16_t rise = 0;
  };

  // The block whose head was read is the next line's: what it comes to.
  void BlockBegun() noexcept;
  // Text of the block in hand, from the character the count stands at:
  // gives the lines of the page that hold it their part.
  void Feed(std::string_view text) noexcept;
  // The chapter could not be read again: the page is shown as far as it
  // was drawn.
  bool Failed(epub::SegmentStatus status) noexcept;
  // The block in hand is over: lines of it that are still to end do.
  void BlockOver() noexcept;
  // A picture that comes first in a block that is a picture: placed in its
  // line, if that is on the page.
  void PlacePicture(const epub::SegmentItem& item) noexcept;
  // The capital the block begins with has been gathered, as much of it as
  // there is: what it comes to, and the filling of it begun if the block's
  // first line is on the page.
  void CapitalSettled() noexcept;
  // What drawing goes on with: after the letter, if one is being filled.
  void GoOn(Draw next) noexcept;
  // One step of filling the letter.
  void FillStep() noexcept;
  void OpenLine(const layout::ChapterLine& line) noexcept;
  // Places the marker of an item of a list, before its first line, which
  // is being opened.
  void PlaceMarker() noexcept;
  // Draws the line of a rule the book shows as one, in its `line`, whose
  // top is `top` pixels down the page's text: in a row of a table set side
  // by side, in its cell's columns.
  void PlaceRule(const layout::ChapterLine& line, std::uint32_t top) noexcept;
  // Places a line all ink, `width` pixels long and `thickness` thick, its
  // left end at `left` and its top at `top` on the panel: in as many pieces
  // as it takes of the page's strip of ink, made now if the page has none
  // so thick. False if there is no room left for the strip.
  bool PlaceInk(std::int32_t left, std::int32_t top, std::uint32_t width, std::uint8_t thickness) noexcept;
  void CloseLine(const layout::ChapterLine& line) noexcept;
  void OnGlyph(const draw::Glyph& glyph, std::int32_t pen, std::int32_t rise) noexcept override;
  void OnStep(const layout::GlyphSink::Step& step) noexcept override;
  // Draws the line under, or through, the stretch of the line being placed
  // that has one, if it has: of `kind`, 0 for under and 1 through.
  void EndTextLine(std::size_t kind) noexcept;

  core::Clock& clock_;
  core::TraceStream& stream_;
  layout::FaceSetting& setting_;
  layout::LinePlacer placer_;

  // The page being drawn: from where, which, its lines, into what, and where
  // on the panel.
  epub::SegmentReader* reader_ = nullptr;
  std::size_t chapter_ = 0;
  std::span<const layout::ChapterLine> lines_;
  GlyphPanel* panel_ = nullptr;
  std::span<std::uint8_t> own_;
  PagePictures* pictures_ = nullptr;
  std::int32_t margin_ = 0;
  std::uint16_t height_ = 0;

  // How far it has got.
  Draw draw_ = Draw::kGo;
  std::size_t lineAt_ = 0;
  bool lineOpen_ = false;
  bool readerPlaced_ = false;     // Which block the reader reads next is known:
  std::uint32_t readerAt_ = 0;    // this one.
  bool failed_ = false;           // The chapter could not be read again.
  std::uint32_t block_ = 0;       // The block in hand,
  epub::SegmentBlock head_;       // its head,
  layout::BlockPlace place_;      // where its lines stand,
  std::uint16_t style_ = 0;       // the style its text is in now, and its own,
  std::uint16_t ownStyle_ = 0;    // the one of text that says nothing,
  std::uint8_t marks_ = 0;        // whether it is underlined and struck through (kUnderlined, kStruck),
  std::uint32_t characters_ = 0;  // and how many of its characters have gone by.
  std::string_view text_;         // What is left of the text item in hand: it lies in the reader's page.
  std::int32_t baseline_ = 0;     // Of the line being placed.
  std::uint16_t lineHeight_ = 0;  // The block's.
  bool blockSeen_ = false;        // Text or a picture has come in the block.
  // Where in the chapter's source document the page's first block began.
  bool sourceKnown_ = false;
  std::uint32_t source_ = 0;
  LeftOut left_;

  // The capital the block in hand begins with, if it is dropped.
  layout::CapitalGatherer capital_;
  bool dropped_ = false;  // It is: letter_ says what it comes to.
  layout::DroppedLetter letter_;
  Draw afterLetter_ = Draw::kItems;  // What drawing goes on with once it is filled.
  std::size_t letterGlyph_ = 0;      // The glyph of it being filled,
  bool filling_ = false;             // which the painter has begun.
  std::int32_t letterLeft_ = 0;      // Where its ink begins on the page,
  std::int32_t letterBaseline_ = 0;  // and its baseline.
  std::uint64_t fillUs_ = 0;         // How long it has taken to fill.
  std::uint32_t ownAt_ = 0;          // Bytes the page's letters, markers and rules take of its own.
  std::uint32_t inkAt_ = 0;          // Where among them the page's strip all ink is,
  std::uint8_t inkThickness_ = 0;    // and how thick: 0 for none yet.

  std::array<TextLine, 2> textLines_{};

  // The painter of letters, and what it works in.
  std::unique_ptr<std::int16_t[]> cells_;
  std::unique_ptr<std::uint8_t[]> gray_;
  std::unique_ptr<draw::LetterPainter> painter_;
};

}  // namespace bn::reader
