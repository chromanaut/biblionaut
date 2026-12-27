#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

#include "core/block_file.h"
#include "core/byte_map.h"
#include "core/clock.h"
#include "core/display.h"
#include "core/input.h"
#include "core/storage.h"
#include "core/trace_stream.h"
#include "draw/font.h"
#include "layout/face_measure.h"
#include "layout/hyphenator.h"
#include "layout/line_breaker.h"
#include "layout/line_placer.h"
#include "layout/paragraph_setter.h"
#include "reader/viewer_menu.h"
#include "ui/glyph_panel.h"
#include "ui/screen.h"

namespace bn::reader {

// What the application shows in place of the test pattern when it is given a
// fonts image (ViewText(), reader/viewers.h): the text of the card's
// /layout/paragraphs.txt, laid out in the image's faces a page at a time, for
// trying faces and sizes on the panel.
//
//   at start           the first page, with a full refresh
//   Right or Down      the next page, with a fast refresh
//   Left or Up         the previous page, with a fast refresh
//   Confirm            the image's next size, from the page shown
//   Back               the other of serif and sans, from the page shown
//
// GlyphPanel shows every fifteenth page turned with a half refresh instead of a
// fast one (GlyphPanel::kHalfEvery).
//
// The viewer reads the text as `bn-lines` reads a file: an empty line ends a
// paragraph, a line end inside a paragraph ends a line of the text there, and
// text between two asterisks is italic. The paragraph setter lays out each
// paragraph in the faces (layout/face_measure.h), and hyphenates it with the
// built-in table of the application's default language, which the viewer
// assumes plain text is in, if there is such a table. The viewer justifies
// every line of a paragraph to the full width except the last. Paragraphs are a
// third of a line apart.
//
// The viewer lays out a paragraph up to kMostParagraphBytes of text,
// kMostStyleChanges asterisks and kMostParagraphLines lines. At the first of
// those limits it cuts the paragraph, and it goes on with the text after the
// next empty line. So a file with no empty line needs no more memory than any
// other.
//
// The viewer reads the image through a core::ByteMap, as a device does; an X4
// or an X3 cannot map the whole of a large image. It holds only the faces it
// lays out text in (draw::FontImage::Hold()): the regular and the italic of the
// serif or the sans at one size, and the fallback face at that size. Changing
// the size or the face releases those and holds the next, and the viewer logs
// how many faces it holds and how much of the image is mapped for them. It logs
// a face that there is no room for, and draws none of the text that face would
// have drawn.
//
// The viewer keeps no picture of the page. Laying out a page produces a list of
// its glyphs, each with the position of its picture on the page
// (layout/line_placer.h computes the positions), and the panel shows the page
// from that list, in black and white and then, on a panel that has grays, in
// its grays (ui/glyph_panel.h). On a page with more glyphs than the list
// holds, the viewer leaves out the rest and logs a line that states this.
//
// Nothing here waits. Tick() works for about kSliceUs and returns. The viewer
// reads a paragraph some bytes at a time and passes it to the setter one call
// at a time, it places the paragraph's lines one at a time, and the panel
// writes a band at a time. So a long paragraph takes many turns of the loop,
// and the buttons keep working around it. The viewer acts on a button once the
// page in progress is laid out and the panel is free. While a page's refresh
// has not begun, the viewer abandons the page, and its grays, for the one that
// the button requests.
//
// The viewer records where each page it has reached begins, as a byte of a
// paragraph's text, so a place stays valid in any face and size. A change of
// size or face lays out the page shown again from where it began, in the new
// faces, and keeps where the pages before it began. Going back shows a page
// that began in other faces or another size from where it began, laid out in
// the faces now in use, and lays out the pages after it again from its end. So
// going forward from any page neither skips text nor shows any twice. A page
// begins with the line that holds its first byte, which in other faces may
// begin a few words earlier. For each page shown, the viewer logs a line that
// states which page it was, counted from the first page of the text, and how
// long each part of showing it took.
//
// Start() allocates the memory for the glyphs of a page, a band, the breaker
// and the setter: about 51 KB for the X4's panel, most of it the glyphs. It
// also allocates 140 KB for the paragraph it is laying out, enough for the
// limits above. If the heap cannot supply either, the viewer logs that and
// shows nothing. Laying out a page allocates nothing except a place in the list
// of where the pages begin.
class TextViewer final : public ui::Screen, private layout::GlyphSink {
 public:
  static constexpr std::string_view kTextPath = "/layout/paragraphs.txt";

  enum class State : std::uint8_t {
    kNotStarted,
    kReady,
    kFailed,  // The image is not a fonts image, the panel failed, or there was no memory.
    kAsleep,
  };

  // The space left around the text, in pixels.
  static constexpr std::uint16_t kMargin = 24;
  // Rows of the panel made and written at a time, and the most glyphs of a page
  // that the viewer places.
  static constexpr std::size_t kBandRows = ui::GlyphPanel::kBandRows;
  static constexpr std::size_t kMostGlyphs = ui::GlyphPanel::kMostGlyphs;
  // The most bytes of a paragraph that the viewer lays out, counting each line
  // end inside it as one byte.
  static constexpr std::size_t kMostParagraphBytes = 65536;
  // The most asterisks in a paragraph. Each one changes the style of the text
  // after it.
  static constexpr std::size_t kMostStyleChanges = 512;
  // The most lines of a paragraph, as laid out. English prose in Noto Serif or
  // Noto Sans on an X4 reaches kMostParagraphBytes first, even at 38 px, where a
  // line holds about 22 bytes.
  static constexpr std::size_t kMostParagraphLines = 3072;
  // Bytes of the file read in a step.
  static constexpr std::size_t kReadBytes = 256;
  // The penalty for a hyphen, the same as the layout check's.
  static constexpr std::uint32_t kHyphenPenalty = 12100;
  // How long Tick() works before it returns.
  static constexpr std::uint64_t kSliceUs = 20'000;

  // A glyph of the page.
  using Placed = ui::GlyphPanel::Placed;

  // The pages a tour shows in each face at each size.
  static constexpr std::size_t kTourPages = 2;

  // `fonts` holds the bytes of the fonts image (draw/font.h), and
  // `defaultLanguage` is the tag of the application's default language; both
  // must outlive the viewer.
  TextViewer(core::Display& display, core::Clock& clock, core::Storage& storage, core::TraceStream& stream,
             core::ByteMap& fonts, std::string_view defaultLanguage);
  ~TextViewer() override;
  TextViewer(const TextViewer&) = delete;
  TextViewer& operator=(const TextViewer&) = delete;

  // Makes the viewer page through the text by itself, for timing it on a device
  // with nobody at the buttons. At each of the image's sizes, from the smallest
  // to the largest, it shows kTourPages pages in the serif or the sans, and
  // then as many in the other if the image has both at that size. The viewer
  // logs a line when the tour is done, and the buttons then work as usual. Call
  // before Start().
  void Tour() noexcept { tour_ = true; }
  bool TourDone() const noexcept { return tourDone_; }

  void Start() noexcept override;
  void OnInput(const core::InputEvent& event) noexcept override;
  void Tick() noexcept override;
  void Sleep() noexcept override;
  bool Resting() const noexcept override { return state_ == State::kAsleep || state_ == State::kFailed; }
  bool WorkWaiting() const noexcept override;

  State CurrentState() const noexcept { return state_; }
  // The page on the panel or on its way there, counted from 0 for the first
  // page of the text; a change of size or face keeps the number of the page
  // shown. And how many pages have been shown in full.
  std::size_t Page() const noexcept { return page_; }
  std::size_t Shown() const noexcept { return shown_; }
  // The sizes the image has, and the one the text is laid out in.
  const std::vector<std::uint16_t>& Sizes() const noexcept { return sizes_; }
  std::uint16_t Size() const noexcept { return sizes_.empty() ? 0 : sizes_[sizeIndex_]; }
  draw::FaceRole Role() const noexcept { return role_; }
  // Whether the page laid out last is the last of the text.
  bool AtEnd() const noexcept { return atEnd_; }
  // Whether the page last shown had its gray pass.
  bool GrayShown() const noexcept { return panel_.GrayShown(); }
  // The page laid out last: its glyphs, its number of lines, and its size.
  std::span<const Placed> Glyphs() const noexcept { return panel_.Glyphs(); }
  std::size_t Lines() const noexcept { return lineCount_; }
  std::uint16_t PageWidth() const noexcept { return panel_.PageWidth(); }
  std::uint16_t PageHeight() const noexcept { return panel_.PageHeight(); }

 private:
  // Where in the text a page begins: a paragraph's place in the file, and a
  // byte of the paragraph's text. The page begins with the line that holds
  // that byte, or with the first line after it if no line holds it.
  struct Place {
    std::uint32_t offset = 0;
    std::uint32_t byte = 0;
  };

  // A list with room for Most items, which Allocate() allocates once.
  template <typename Item, std::size_t Most>
  class BoundedList {
   public:
    // False if the heap cannot supply the memory.
    [[nodiscard]] bool Allocate() noexcept {
      items_.reset(new (std::nothrow) Item[Most]);
      return items_ != nullptr;
    }
    void Clear() noexcept { size_ = 0; }
    // False if the list is full; it then does not add the item.
    [[nodiscard]] bool Add(const Item& item) noexcept {
      if (Full()) {
        return false;
      }
      items_[size_] = item;
      ++size_;
      return true;
    }
    bool Full() const noexcept { return size_ == Most; }
    std::span<const Item> Items() const noexcept { return {items_.get(), size_}; }

   private:
    std::unique_ptr<Item[]> items_;
    std::size_t size_ = 0;
  };

  using LineList = BoundedList<layout::TextLine, kMostParagraphLines>;

  // One paragraph, read and laid out.
  struct Paragraph {
    std::uint32_t offset = 0;  // Where it begins in the file,
    std::uint32_t next = 0;    // and where to look for the one after it.
    bool found = false;        // False at the end of the text.
    bool cut = false;          // Whether something of it did not fit in `text` or `styles`.
    // Its text, with a line feed where the file ends a line of it.
    BoundedList<char, kMostParagraphBytes> text;
    // From which byte, which style.
    BoundedList<std::pair<std::uint32_t, std::uint16_t>, kMostStyleChanges> styles;
    LineList lines;

    [[nodiscard]] bool Allocate() noexcept { return text.Allocate() && styles.Allocate() && lines.Allocate(); }
    // Empties it, for the paragraph that begins at `at` in the file.
    void Begin(std::uint32_t at) noexcept;
    std::string_view Text() const noexcept { return {text.Items().data(), text.Items().size()}; }
    // Add a byte of its text, and a change of style at the text's end. Once
    // one of them has had no room, the paragraph is cut and neither adds
    // anything more.
    void AddByte(char byte) noexcept;
    void ChangeStyle(std::uint16_t style) noexcept;
  };

  // Keeps the lines that the setter emits, until `into` is full.
  class LineKeeper final : public layout::TextLineSink {
   public:
    void OnLine(const layout::TextLine& line) noexcept override;
    LineList* into = nullptr;
  };

  enum class Phase : std::uint8_t {
    kIdle,
    kSetting,  // A page being laid out: its glyphs being placed.
    kShowing,  // The panel showing it.
  };

  // The stage a paragraph is at, on the way to a page.
  enum class Making : std::uint8_t {
    kFinding,    // Looking for its place in the file.
    kReading,    // Reading its bytes.
    kFeeding,    // Passing its text to the setter.
    kFinishing,  // The setter producing the last lines.
    kPlacing,    // Placing its lines on the page.
  };

  // What a button requested, which the viewer does when it can.
  enum class Asked : std::uint8_t { kNothing, kNext, kPrevious, kSize, kFace };

  // Selects the faces in use from the role and the size: releases the faces it
  // holds, and with them the glyphs of the page laid out in them, and holds the
  // new ones.
  void UseFaces() noexcept;
  // What a tour does when a page has been shown.
  void TourOn() noexcept;
  // Does what a button requested, if the viewer can do it from the page shown.
  // True if there is now a page to lay out.
  bool TakeAsked() noexcept;
  void BeginPage() noexcept;
  // One step of laying out the page. True when the page is laid out.
  bool SetStep() noexcept;
  // The paragraph has every line that it will have: places them.
  void LinesKept() noexcept;
  // Places the paragraph's lines from the one the page begins with.
  void BeginPlacing() noexcept;
  bool ReadStep() noexcept;  // True when the paragraph is read, or there is none.
  bool FeedStep() noexcept;  // True when the setter has received all of it.
  void PageSet() noexcept;
  // Places `line` of the paragraph with its baseline `baseline` pixels down.
  void PlaceLine(const layout::TextLine& line, std::int32_t baseline) noexcept;
  // A glyph of the line being placed.
  void OnGlyph(const draw::Glyph& glyph, std::int32_t pen, std::int32_t rise) noexcept override;
  // Plain text has nothing under or through it, and no pictures.
  void OnStep(const layout::GlyphSink::Step& /*step*/) noexcept override {}
  void OnPicture(std::int32_t /*pen*/, std::uint16_t /*width*/) noexcept override {}
  void Finished() noexcept;
  void Fail() noexcept;

  ViewerMenu menu_{ViewerMenu::Kind::kText};
  core::Display& display_;
  core::Clock& clock_;
  core::Storage& storage_;
  core::TraceStream& stream_;
  core::ByteMap& fontMap_;
  std::string_view defaultLanguage_;

  // A tour: how many pages of its face and size have been shown, whether
  // the other face has had its turn at this size, and how many sizes are
  // done.
  bool tour_ = false;
  bool tourDone_ = false;
  bool tourOtherFace_ = false;
  std::size_t tourPages_ = 0;
  std::size_t tourSizes_ = 0;

  State state_ = State::kNotStarted;
  Phase phase_ = Phase::kIdle;
  Asked asked_ = Asked::kNothing;
  bool sleepAsked_ = false;
  bool pageWanted_ = false;

  // The faces.
  draw::FontImage fonts_;
  std::vector<std::uint16_t> sizes_;
  std::size_t sizeIndex_ = 0;
  draw::FaceRole role_ = draw::FaceRole::kSerif;
  layout::FaceMeasure measure_;
  layout::Hyphenator hyphenator_;
  std::uint16_t lineHeight_ = 0;
  std::uint16_t ascent_ = 0;

  // The text, and where the pages that the viewer has reached begin.
  std::array<std::uint8_t, 4096> fileBuffer_{};
  core::BlockFile file_{fileBuffer_};
  std::vector<Place> pages_;
  std::size_t page_ = 0;
  // The first of pages_ that the viewer laid out in the faces now in use. The
  // places before it are where pages began in other faces or sizes.
  std::size_t fresh_ = 0;
  std::size_t shown_ = 0;
  bool atEnd_ = false;

  // The paragraph being laid out, and how far that work has gone.
  Paragraph paragraph_;
  bool paragraphSet_ = false;
  Making making_ = Making::kFinding;
  std::uint16_t readStyle_ = 0;
  bool readLineHasText_ = false;
  bool readLineBegun_ = false;
  bool readCrWaiting_ = false;
  std::size_t feedAt_ = 0;
  std::size_t feedStyleAt_ = 0;
  std::uint16_t feedStyle_ = 0;

  // The page being laid out, and the line of the paragraph to place next.
  Place at_;
  std::size_t lineAt_ = 0;
  std::int32_t top_ = 0;
  std::size_t lineCount_ = 0;
  std::int32_t baseline_ = 0;  // Of the line being placed.

  // The setter and what it works in.
  std::unique_ptr<layout::LineBreaker::Node[]> nodes_;
  std::unique_ptr<layout::ParagraphSetter::Record[]> records_;
  std::unique_ptr<layout::ParagraphSetter> setter_;
  LineKeeper lines_;

  // The page's glyphs and the panel, and the line placer, which positions a
  // line's glyphs.
  ui::GlyphPanel panel_;
  layout::LinePlacer placer_;

  // How long laying out the page took.
  std::uint64_t setUs_ = 0;
};

}  // namespace bn::reader
