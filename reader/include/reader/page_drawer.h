#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

#include "books/footnote.h"
#include "books/page_pictures.h"
#include "books/workspace.h"
#include "core/clock.h"
#include "core/trace_stream.h"
#include "draw/font.h"
#include "draw/letter.h"
#include "epub/segment.h"
#include "layout/block_cursor.h"
#include "layout/capital_gatherer.h"
#include "layout/chapter_lines.h"
#include "layout/face_measure.h"
#include "layout/face_setting.h"
#include "layout/line_placer.h"
#include "ui/glyph_panel.h"

namespace bn::reader {

// Draws a page of a book's chapter for the book viewer (reader/book_viewer.h).
// Its input is the lines that the chapter pager chose for the page
// (layout/chapter_pager.h). Its output is their glyphs, drop caps, markers,
// rules, lines under text and pictures, placed in a glyph panel
// (ui/glyph_panel.h).
//
// The pager records which lines are on a page, but not their text. So the
// drawer reads the blocks that the lines belong to again from the chapter: the
// first by the chapter's index, and the rest in order after it. It asks the
// face setting about each block in the order that the pager asked, and places
// each line's glyphs (layout/line_placer.h) where the block's place and the
// line's top put them, as far in from each edge of the panel as the margin that
// the drawer was given.
//
// Where the pager laid out a drop cap beside the block's first lines, the
// drawer draws it beside them, as the face setting lays it out
// (layout::FaceSetting::Dropped()). It gathers the capital's characters from
// the block's text as the pager gathered them (layout::CapitalGatherer). It
// fills the capital from its font file (layout::FaceSetting::PaintCapital()) or
// from the image's outlines (draw::LetterPainter), in the page's memory for
// bitmaps (Target::bitmaps). A capital from a font file that does not fit there
// goes in the unused end of the panel's placement list
// (ui::GlyphPanel::TakeSpare()). The lines beside the capital begin as far in as
// the capital is wide or, in a block read from right to left, end that far
// short. The drawer logs a line for each capital that reports its layout and how
// long filling it took. It does not draw a letter that has no room left, and
// Left() counts it.
//
// Where the capital is a picture, which is one that comes before any of the
// block's characters, the drawer adds it to the page's pictures at the size
// that the face setting gives it, and places it beside the lines as it places
// a letter. It does not place one past the page's eighth box, and Left()
// counts it.
//
// The drawer places the markers before a list item with the item's first line,
// where that line is on the page, as the face setting lays them out
// (layout::FaceSetting::Markers()): the item's own, and those of the items
// around it whose first line it also is. It places a marker's text with the line's
// glyphs, on its baseline. It paints a circle or a square as a bitmap
// (draw::PaintMarker()) in the page's memory for bitmaps, and does not draw
// such a marker if no room is left there; Left() counts it. The face
// setting knows the margin (layout::ReadingChoices::pageMargin), so that a
// marker reaches into it as far as the panel's edge and no further. Where an
// item's marker would reach further, the face setting moves the item's lines
// inward by the difference.
//
// The drawer draws the line of a rule that the book shows as a line in the
// rule's empty line, as the face setting lays it out
// (layout::FaceSetting::Rule()). In a row of a table laid out side by side, it
// draws that line within the rule's cell's columns. A rule that the book shows
// as space is only its empty line.
//
// The drawer draws a line under or through text that the book underlines or
// strikes through, where the face setting places that line for the text's face
// (layout::FaceSetting::Lines()). It draws one line of each kind for each
// stretch of a line of text that has that kind. That line runs from the
// stretch's first glyph to the end of its last glyph, covers the spaces between
// its words and the justification spread among them, and does not reach past
// the last glyph. Its height and thickness are those that the stretch's first
// text specifies, and it is raised or lowered from the line's baseline as that
// text is. The line placer reports where its text goes (layout::LinePlacer and
// its marks).
//
// The lines of rules and of text are rectangles of ink (GlyphPanel::PlaceInk()).
//
// The drawer draws a block that is a picture in its line: as high as the line,
// as wide as that height makes it within the line's width, and aligned across
// as the block's lines are. It adds the picture to the page's pictures
// (books/page_pictures.h), which the viewer makes at the size they are shown
// before it shows the page. It places the picture in the panel as a box whose
// rows those pictures fill. It does not place a picture whose size the chapter
// does not know, or that the page has no room for, and Left() counts it.
//
// The drawer draws an inline picture in a line of text where the line placer
// reports it (layout::GlyphSink::OnPicture()), at the size and height that
// the setting returns for it (layout::FaceSetting::MeasureInline()), which are
// those that the pager laid it out at. It passes the picture's byte to the
// placer in the style that the setting returns, as the pager passed it to the
// setter. It adds the picture as a bitmap (PagePictures::AddBitmap()), and
// places the bitmap with the page's glyphs, as many times as the page has the
// picture. PagePictures rejects the bitmap if the memory for bitmaps has too
// little room, if the page already has PagePictures::kMostBitmaps of them, or
// if the picture is larger than PagePictures::kLargestBitmap. The drawer then
// adds the picture as a box, as it does a picture on a line of its own. A
// picture whose size the chapter does not record stays a character of the text
// around it, which the face draws as a character it lacks.
//
// What the drawer does not draw yet: a drawing, whose place it leaves empty;
// and the line under or through a drop cap.
//
// The drawer waits for nothing but the font worker, the task that draws glyphs
// from font files. Step() does one piece of the drawing and returns: it goes to
// a block by the chapter's index or reads a piece of the chapter, passes the
// line placer at most kFeedBytes of a block's text, or fills a drop cap: all of
// it from a font file, or a strip of it from the image's outlines. If the drawer
// cannot read the chapter again, it stops drawing and logs a line that reports
// this. ReadStatus() then returns why, and the page is not whole: the viewer
// decides whether to try again (reader/book_viewer.h).
//
// Start() allocates about 12 KB for the letter painter, but only if the fonts
// image has outlines.
class PageDrawer final : private layout::GlyphSink {
 public:
  // The most bytes of a block's text that the drawer passes the line placer in
  // a step.
  static constexpr std::size_t kFeedBytes = 512;
  // The widest a letter's picture can be, which Start() sizes the painter's
  // memory for.
  static constexpr std::size_t kWidestLetter = 255;

  // Where a page is drawn. `panel` holds the list of its glyphs. `bitmaps` is
  // the memory for its bitmaps, which the panel reads
  // (GlyphPanel::UseBitmaps()): the drawer fills those of drop caps and
  // markers, and PagePictures those of inline pictures. `pictures` supplies the
  // rows of the other pictures. Each must stay unchanged until the panel has
  // shown the page or released it.
  struct Target {
    ui::GlyphPanel& panel;
    std::span<std::uint8_t> bitmaps;
    PagePictures& pictures;
  };

  // What the drawer did not draw on the page for lack of room, or did not
  // place.
  struct LeftOut {
    std::size_t letters = 0;   // Glyphs of drop caps.
    std::size_t markers = 0;   // Markers drawn as pictures.
    std::size_t pictures = 0;  // Pictures not placed, for lack of room or of a size.
  };

  // `setting` lays out the blocks as the person reading chose, in the faces
  // that `measure` measures; both must outlast the drawer.
  PageDrawer(core::Clock& clock, core::TraceStream& stream, layout::FaceSetting& setting,
             layout::FaceMeasure& measure) noexcept;
  ~PageDrawer();
  PageDrawer(const PageDrawer&) = delete;
  PageDrawer& operator=(const PageDrawer&) = delete;

  // Allocates the painter in the supplied region or on the heap.
  // On failure the drawer draws nothing.
  bool Start(WorkspaceRegion* region = nullptr) noexcept;
  // Frees that memory: the drawer draws nothing until the next Start().
  void Stop() noexcept;

  // Begins drawing into `target` the page whose lines are `lines`, in the
  // chapter that `reader` has open; Begin() clears `target` first. The page's
  // text is `margin` in from the panel's left and right edges, begins `top`
  // below the panel's top edge, and is `height` high. `chapter` is the
  // chapter's number, counted from 0, for a line of log text. `reader`,
  // `lines` and `target` must stay unchanged until the page is drawn.
  void Begin(epub::SegmentReader& reader, std::size_t chapter, std::span<const layout::ChapterLine> lines,
             const Target& target, std::uint16_t margin, std::uint16_t top, std::uint16_t height) noexcept;
  // One step of drawing. Returns true when the drawer has placed all the page's
  // glyphs and added its pictures, or could not read the chapter again.
  bool Step() noexcept;
  // kOk, or why the drawer could not read the chapter again, so that the target
  // holds only part of the page.
  epub::SegmentStatus ReadStatus() const noexcept { return readStatus_; }

  // Of the page last drawn: whether the drawer found where its first block
  // began in the chapter's source document, which the viewer saves the page's
  // place with, and where that is; and what the drawer left out.
  bool SourceKnown() const noexcept { return sourceKnown_; }
  std::uint32_t Source() const noexcept { return source_; }
  std::uint32_t PageCharacters() const noexcept { return pageCharacters_; }
  // The furthest character reached by a complete drawing, in chapter order.
  std::optional<std::uint32_t> Through() const noexcept {
    return readStatus_ != epub::SegmentStatus::kOk || lineAt_ != lines_.size() ? std::nullopt : std::optional{through_};
  }
  // Take these only once the panel has shown the page. Drawing ahead
  // collects a different set of references.
  std::vector<Footnote> TakeFootnotes() noexcept { return std::move(footnotes_); }
  const LeftOut& Left() const noexcept { return left_; }

 private:
  // How far the drawer has progressed with the block of the next line.
  enum class Draw : std::uint8_t {
    kGo,         // The drawer goes to the block next.
    kGoing,      // The cursor is on its way there.
    kHead,       // The drawer reads its head next.
    kFirstItem,  // A plain paragraph may use the extra face.
    kFace,       // Gather adjacent text before choosing the face.
    kItems,      // The drawer is reading its items.
    kText,       // The drawer is passing its text to the line placer.
    kLetter,     // The drawer is filling its drop cap's picture.
  };

  // The marks that the drawer passes the line placer with text.
  static constexpr std::uint8_t kUnderlined = 1;
  static constexpr std::uint8_t kStruck = 2;
  // A stretch of the line being placed that is underlined or struck through:
  // where it begins, where its last glyph ends, where it ends with the spaces
  // after that glyph, and the style and the rise of its first text.
  struct TextLine {
    bool open = false;
    std::int32_t from = 0;
    std::int32_t to = 0;
    std::int32_t spaced = 0;
    std::uint16_t style = 0;
    std::int16_t rise = 0;
  };

  // How going to the next line's block stands. Returns what Step() does.
  bool Went(layout::BlockCursor::Going going) noexcept;
  // The drawer has read the head of the next line's block: asks the face
  // setting what the block resolves to.
  void BlockBegun() noexcept;
  // Text of the current block, from the character that the count has reached:
  // passes each line of the page that holds part of it that part.
  void Feed(std::string_view text) noexcept;
  // The drawer could not read the chapter again: ends the drawing, and returns
  // true.
  bool Failed(epub::SegmentStatus status) noexcept;
  // The current block has ended: closes its lines that have not ended yet.
  void BlockOver() noexcept;
  // Places a picture that comes first in a block that is a picture in its line,
  // if that line is on the page.
  void PlacePicture(const epub::SegmentItem& item) noexcept;
  // The drawer has gathered the characters of the capital that the block
  // begins with, as many as there are: passes them to DropCapital(), if there
  // are any.
  void CapitalSettled() noexcept;
  // The block's capital is known: asks the face setting how to lay it out. If
  // the setting drops it and the block's first line is on the page, places its
  // picture, or begins filling its letters.
  void DropCapital(const layout::Capital& capital) noexcept;
  // The picture `item` as the document declares it, with what the chapter
  // records about its file, which this reads into `sized`. Ends the drawing if
  // storage fails that read: the pager laid the page out by that record.
  layout::DeclaredPicture Declared(const epub::SegmentItem& item, epub::SegmentPicture& sized) noexcept;
  // Sets what the drawer does next: after the letter, if it is filling one.
  void GoOn(Draw next) noexcept;
  // One step of filling the letter.
  bool FillFileCapital() noexcept;
  void FillStep() noexcept;
  void OpenLine(const layout::ChapterLine& line) noexcept;
  // Places the markers of a list item before the item's first line, which the
  // drawer is opening, or before the drop cap that the line stands beside.
  void PlaceMarkers(bool besideCapital) noexcept;
  void PlaceMarker(const layout::ListMarker& marker) noexcept;
  // Draws the line of a rule that the book shows as a line, in its `line`,
  // whose top is `top` pixels down the page's text. In a row of a table laid
  // out side by side, it draws the line within its cell's columns.
  void PlaceRule(const layout::ChapterLine& line, std::uint32_t top) noexcept;
  void CloseLine(const layout::ChapterLine& line) noexcept;
  void OnGlyph(const draw::Glyph& glyph, std::int32_t pen, std::int32_t rise) noexcept override;
  void OnStep(const layout::GlyphSink::Step& step) noexcept override;
  void OnPicture(std::int32_t pen, std::uint16_t width) noexcept override;
  // Measures an inline picture that is not on a line of its own, as the pager
  // measured it, and passes its byte to the placer next.
  void GiveInline(const epub::SegmentItem& item) noexcept;
  // Draws the line under or through the stretch of the line being placed, if
  // such a stretch is open: `kind` is 0 for under and 1 for through.
  void EndTextLine(std::size_t kind) noexcept;

  core::Clock& clock_;
  core::TraceStream& stream_;
  layout::FaceSetting& setting_;
  layout::LinePlacer placer_;

  // The page being drawn: the segment reader it is read from, its chapter, its
  // lines, what it is drawn into, and where on the panel.
  epub::SegmentReader* reader_ = nullptr;
  std::size_t chapter_ = 0;
  std::span<const layout::ChapterLine> lines_;
  ui::GlyphPanel* panel_ = nullptr;
  std::span<std::uint8_t> bitmaps_;
  PagePictures* pictures_ = nullptr;
  std::int32_t margin_ = 0;
  std::int32_t top_ = 0;
  std::uint16_t height_ = 0;

  // How far the drawer has progressed.
  Draw draw_ = Draw::kGo;
  std::size_t lineAt_ = 0;
  bool lineOpen_ = false;
  layout::BlockCursor cursor_;  // Where in the chapter the segment reader is.
  // kOk, or why the drawer could not read the chapter again.
  epub::SegmentStatus readStatus_ = epub::SegmentStatus::kOk;
  std::uint32_t block_ = 0;       // The current block,
  epub::SegmentBlock head_;       // its head,
  layout::BlockPlace place_;      // where its lines stand,
  std::uint16_t style_ = 0;       // the style its text is in now, and its own,
  std::uint16_t ownStyle_ = 0;    // the style of a run that specifies none,
  std::uint8_t marks_ = 0;        // whether it is underlined and struck through (kUnderlined, kStruck),
  std::uint32_t characters_ = 0;  // and how many of its characters the drawer has passed.
  std::string_view text_;         // What is left of the current text item: it lies in the segment reader's page;
  std::uint16_t textStyle_ = 0;   // and the style it is passed in.
  // The inline picture whose byte the drawer passes, and how it is drawn.
  std::uint16_t inlineNumber_ = 0;
  layout::InlinePicture inline_;
  std::int32_t baseline_ = 0;     // Of the line being placed.
  std::uint16_t lineHeight_ = 0;  // The block's.
  bool blockSeen_ = false;        // The block has had text or a picture.
  // Where in the chapter's source document the page's first block began.
  bool sourceKnown_ = false;
  std::uint32_t source_ = 0;
  std::uint32_t through_ = 0;
  std::uint32_t pageCharacters_ = 0;
  LeftOut left_;

  void MarkFootnote(std::string_view text) noexcept;
  std::vector<Footnote> footnotes_;
  std::optional<Footnote> reference_;
  bool marking_ = false;
  bool raised_ = false;

  // The capital that the current block begins with, if it is a drop cap.
  layout::CapitalGatherer capital_;
  layout::DroppedCapital dropped_;     // Its layout, beside no line if it is not dropped.
  Draw afterLetter_ = Draw::kItems;    // What the drawer does next once it has filled the letter.
  std::size_t letterGlyph_ = 0;        // The glyph of its letters that the drawer is filling,
  bool filling_ = false;               // which the painter has begun.
  std::int32_t letterLeft_ = 0;        // Where their ink begins on the page,
  std::int32_t letterBaseline_ = 0;    // and their baseline.
  std::uint64_t fillUs_ = 0;           // How long they have taken to fill.
  std::uint32_t bitmapBytesUsed_ = 0;  // Of bitmaps_, by the page's drop caps, markers, and pictures.

  std::array<TextLine, 2> textLines_{};

  // The letter painter, and the memory it works in.
  WorkspacePtr<std::int16_t[]> cells_;
  WorkspacePtr<std::uint8_t[]> gray_;
  WorkspacePtr<draw::LetterPainter> painter_;
};

}  // namespace bn::reader
