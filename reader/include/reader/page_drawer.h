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

// Draws a page of a chapter. docs/page-drawer.md explains the design.
//
// Its input is the list of lines that the chapter pager has chosen for the
// page, and the segment reader with the chapter open. It reads the text of
// these lines again, and places their glyphs, drop caps, markers, rules, and
// pictures in a glyph panel. It also collects the page's links to notes, for
// the footnotes.
//
// Call Start() once, then Begin() for each page, and Step() until it returns
// true. Then check ReadStatus(): if it is not kOk, the page is incomplete.
// Left() counts the parts that the drawer left out.
//
// Step() waits only for the font worker, the task that draws glyphs from font
// files. Used by one task.
class PageDrawer final : private layout::GlyphSink {
 public:
  // The most bytes of text that a step passes to the line placer.
  static constexpr std::size_t kFeedBytes = 512;
  // The widest glyph of a drop cap that the painter's memory has room for.
  static constexpr std::size_t kWidestLetter = 255;

  // The memory for a page. It must stay unchanged until the panel has shown the
  // page or released it.
  struct Target {
    ui::GlyphPanel& panel;
    // The same bytes as in GlyphPanel::UseBitmaps(). The drawer fills the
    // bitmaps of drop caps and markers, and PagePictures those of inline
    // pictures.
    std::span<std::uint8_t> bitmaps;
    PagePictures& pictures;
  };

  // The number of parts that the drawer left out of the page.
  struct LeftOut {
    std::size_t letters = 0;   // Glyphs of drop caps.
    std::size_t markers = 0;   // Markers that are bitmaps.
    std::size_t pictures = 0;  // Pictures without room or without a known size.
  };

  // `setting` must use `measure`. All the arguments must outlast the drawer.
  PageDrawer(core::Clock& clock, core::TraceStream& stream, layout::FaceSetting& setting,
             layout::FaceMeasure& measure) noexcept;
  ~PageDrawer();
  PageDrawer(const PageDrawer&) = delete;
  PageDrawer& operator=(const PageDrawer&) = delete;

  // If the fonts image has outlines, allocates the letter painter, in `region`
  // or on the heap. Returns false if there is not enough memory. Do not draw
  // after a failure.
  bool Start(WorkspaceRegion* region = nullptr) noexcept;
  // Frees that memory. Do not draw until the next Start().
  void Stop() noexcept;

  // Clears `target`, and begins to draw the page with the lines `lines` of the
  // chapter that `reader` has open. The text begins `margin` pixels from the
  // panel's left edge and `top` pixels from its top edge, and is `height`
  // pixels high. `chapter` counts from 0 and is only for the log. `reader` and
  // `lines` must stay unchanged until the page is complete.
  void Begin(epub::SegmentReader& reader, std::size_t chapter, std::span<const layout::ChapterLine> lines,
             const Target& target, std::uint16_t margin, std::uint16_t top, std::uint16_t height) noexcept;
  // Does one step. Returns true when the page is complete, or when the drawer
  // could not read the chapter.
  bool Step() noexcept;
  // Returns kOk, or the reason why the drawer could not read the chapter.
  epub::SegmentStatus ReadStatus() const noexcept { return readStatus_; }

  // The functions below describe the last page that the drawer drew.

  // Returns whether the drawer has found the value of Source().
  bool SourceKnown() const noexcept { return sourceKnown_; }
  // Returns where the page's first block begins in the chapter's source
  // document. For a block past the last indexed block, this is where the last
  // indexed block begins.
  std::uint32_t Source() const noexcept { return source_; }
  // Returns the number of characters in the page's lines, without the large
  // inline pictures on their own lines (layout::kLinePicture).
  std::uint32_t PageCharacters() const noexcept { return pageCharacters_; }
  // Returns the last character of the chapter that the page reaches, or nothing
  // if the page is incomplete.
  std::optional<std::uint32_t> Through() const noexcept {
    return readStatus_ != epub::SegmentStatus::kOk || lineAt_ != lines_.size() ? std::nullopt : std::optional{through_};
  }
  // Returns the page's links to notes, and removes them from the drawer. For a
  // page that the viewer prepared ahead, call it only after the panel has shown
  // that page.
  std::vector<Footnote> TakeFootnotes() noexcept { return std::move(footnotes_); }
  const LeftOut& Left() const noexcept { return left_; }

 private:
  // The next step. "The block" is the block of the next line to draw.
  enum class Draw : std::uint8_t {
    kGo,         // Begin to move to the block.
    kGoing,      // Continue the move.
    kHead,       // Read its head.
    kFirstItem,  // Read its first item, for a block that may use the paragraph face.
    kFace,       // Gather its text, and choose its face.
    kItems,      // Read its next item.
    kText,       // Pass text to the line placer.
    kLetter,     // Fill its drop cap.
  };

  // The marks of text for the line placer.
  static constexpr std::uint8_t kUnderlined = 1;
  static constexpr std::uint8_t kStruck = 2;
  // A stretch of underlined or struck text in the current line.
  struct TextLine {
    bool open = false;
    std::int32_t from = 0;    // The start of its first glyph.
    std::int32_t to = 0;      // The end of its last glyph.
    std::int32_t spaced = 0;  // The end of the spaces after that glyph.
    // The style and the rise of its first text.
    std::uint16_t style = 0;
    std::int16_t rise = 0;
  };

  // Handles the result of a cursor's move. Returns the result for Step().
  bool Went(layout::BlockCursor::Going going) noexcept;
  // Prepares for the block whose head the drawer has read.
  void BlockBegun() noexcept;
  // Passes the next text of the block to the line placer, and skips the parts
  // that are not on the page.
  void Feed(std::string_view text) noexcept;
  // Logs and records that the drawer could not read the chapter. Returns true.
  bool Failed(epub::SegmentStatus status) noexcept;
  // Ends the block's remaining lines.
  void BlockOver() noexcept;
  // Places a picture that is on its own line, if that line is on the page.
  void PlacePicture(const epub::SegmentItem& item) noexcept;
  // Passes the characters that capital_ has gathered to DropCapital().
  void CapitalSettled() noexcept;
  // Measures the drop cap. If the block's first line is on the page, places the
  // drop cap's picture, or begins to fill its glyphs.
  void DropCapital(const layout::Capital& capital) noexcept;
  // Returns the picture's size in the document, with the chapter's record of
  // its file, which it reads into `sized`. If the card fails, ends the drawing,
  // because the page's layout depends on that record.
  layout::DeclaredPicture Declared(const epub::SegmentItem& item, epub::SegmentPicture& sized) noexcept;
  // Sets the next step, or the step after the drop cap while the drawer fills
  // one.
  void GoOn(Draw next) noexcept;
  // Draws and places all the glyphs of a drop cap from a font file. Returns
  // false if they have no room, or the font worker fails.
  bool FillFileCapital() noexcept;
  // Does one step of filling the drop cap.
  void FillStep() noexcept;
  void OpenLine(const layout::ChapterLine& line) noexcept;
  // Places the markers of a list item, before its first line or its drop cap.
  void PlaceMarkers(bool besideCapital) noexcept;
  void PlaceMarker(const layout::ListMarker& marker) noexcept;
  // Draws a rule in `line`, unless the book shows the rule as space. `top` is
  // the line's distance from the top of the page's text.
  void PlaceRule(const layout::ChapterLine& line, std::uint32_t top) noexcept;
  void CloseLine(const layout::ChapterLine& line) noexcept;
  void OnGlyph(const draw::Glyph& glyph, std::int32_t pen, std::int32_t rise) noexcept override;
  void OnStep(const layout::GlyphSink::Step& step) noexcept override;
  void OnPicture(std::int32_t pen, std::uint16_t width) noexcept override;
  // Measures an inline picture, and prepares the byte that represents it for
  // the line placer.
  void GiveInline(const epub::SegmentItem& item) noexcept;
  // Ends the open stretch, if there is one, and draws its line. `kind` is 0 for
  // underlined text, and 1 for struck text.
  void EndTextLine(std::size_t kind) noexcept;

  core::Clock& clock_;
  core::TraceStream& stream_;
  layout::FaceSetting& setting_;
  layout::LinePlacer placer_;

  // The arguments of Begin().
  epub::SegmentReader* reader_ = nullptr;
  std::size_t chapter_ = 0;
  std::span<const layout::ChapterLine> lines_;
  ui::GlyphPanel* panel_ = nullptr;
  std::span<std::uint8_t> bitmaps_;
  PagePictures* pictures_ = nullptr;
  std::int32_t margin_ = 0;
  std::int32_t top_ = 0;
  std::uint16_t height_ = 0;

  Draw draw_ = Draw::kGo;
  std::size_t lineAt_ = 0;  // The index of the next line to complete.
  bool lineOpen_ = false;
  layout::BlockCursor cursor_;  // Moves the segment reader to the blocks.
  epub::SegmentStatus readStatus_ = epub::SegmentStatus::kOk;
  // The current block.
  std::uint32_t block_ = 0;
  epub::SegmentBlock head_;
  layout::BlockPlace place_;
  std::uint16_t style_ = 0;       // The style of the current run.
  std::uint16_t ownStyle_ = 0;    // The style of a run that specifies none.
  std::uint8_t marks_ = 0;        // The marks of the current run.
  std::uint32_t characters_ = 0;  // The number of characters of the block that the drawer has read.
  // The rest of the current text item, which points into the segment reader's
  // memory.
  std::string_view text_;
  std::uint16_t textStyle_ = 0;
  // The inline picture whose byte is in text_.
  std::uint16_t inlineNumber_ = 0;
  layout::InlinePicture inline_;
  std::int32_t baseline_ = 0;     // The baseline of the current line.
  std::uint16_t lineHeight_ = 0;  // The line height of the block.
  bool blockSeen_ = false;        // The drawer has read text or a picture of the block.
  bool sourceKnown_ = false;
  std::uint32_t source_ = 0;
  std::uint32_t through_ = 0;
  std::uint32_t pageCharacters_ = 0;
  LeftOut left_;

  // Adds `text` to the marker of the current link to a note. The first text of
  // a link on the page adds the link to footnotes_.
  void MarkFootnote(std::string_view text) noexcept;
  std::vector<Footnote> footnotes_;
  std::optional<Footnote> reference_;  // The current link, until the page has text of it.
  bool marking_ = false;               // The text belongs to the last link in footnotes_.
  bool raised_ = false;                // The current run is raised.

  // The current block's drop cap.
  layout::CapitalGatherer capital_;
  layout::DroppedCapital dropped_;   // Its layout. `lines` is 0 if there is none.
  Draw afterLetter_ = Draw::kItems;  // The step after the drop cap is complete.
  std::size_t letterGlyph_ = 0;      // The index of the glyph to fill.
  bool filling_ = false;             // The painter has begun that glyph.
  std::int32_t letterLeft_ = 0;
  std::int32_t letterBaseline_ = 0;
  std::uint64_t fillUs_ = 0;           // The time to fill the glyphs.
  std::uint32_t bitmapBytesUsed_ = 0;  // The used bytes of bitmaps_, for the whole page.

  std::array<TextLine, 2> textLines_{};  // Underlined text, and struck text.

  // The letter painter and its memory.
  WorkspacePtr<std::int16_t[]> cells_;
  WorkspacePtr<std::uint8_t[]> gray_;
  WorkspacePtr<draw::LetterPainter> painter_;
};

}  // namespace bn::reader
