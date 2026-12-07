#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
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
#include "reader/glyph_panel.h"
#include "reader/screen.h"

namespace bn::reader {

// What the application shows in place of the test pattern when it is given
// a fonts image (App::ViewText()): the text of the card's
// /layout/paragraphs.txt, set in the image's faces a page at a time, for
// trying faces and sizes on the panel.
//
//   at start           the first page, by a full refresh
//   Right or Down      the next page, by a fast refresh
//   Left or Up         the page before, by a fast refresh
//   Confirm            the next size of the image's, from the page shown
//   Back               serif or sans, the other of them, from the page shown
//
// GlyphPanel shows every fifteenth page turned by a half refresh instead of
// a fast one (GlyphPanel::kHalfEvery).
//
// The text is read as `bn-lines` reads a file: an empty line ends a
// paragraph, a line end inside one is a line the text ends, and what is
// between two asterisks is in italic. Each paragraph is set by the
// paragraph setter in the faces (layout/face_measure.h), hyphenated by the
// built-in table of the reader's default language, which plain text is taken
// to be in, if there is one; with lines spread to the full width
// but the last; a paragraph longer than kMostParagraphBytes is cut there.
// Paragraphs are a third of a line apart.
//
// The viewer reads the image through a core::ByteMap, as a device does; an
// X4 or an X3 cannot map the whole of a large image. It holds only the faces
// it lays out text in (draw::FontImage::Hold()): the regular and the italic
// of the serif or the sans at one size, and the fallback face at that size.
// Changing the size or the face releases those and holds the next, and the
// viewer logs how many faces it holds and how much of the image is mapped
// for them. It logs a face that there is no room for, and draws nothing of
// the text that face would have drawn.
//
// No picture of the page is kept. Setting a page leaves a list of its
// glyphs, each with where on the page its picture goes
// (layout/line_placer.h says where), and the panel is shown the page from
// that list, in black and white and then, on a panel that has them, in its
// grays (reader/glyph_panel.h). A page of more glyphs than the list holds
// has the rest left out, and a line says so.
//
// Nothing here waits. Tick() works for about kSliceUs and returns: a
// paragraph is read some bytes at a time and given to the setter a call at
// a time, its lines are placed one at a time, and the panel is written a
// band at a time; so a long paragraph takes many turns of the loop, and the
// buttons go on around it. What a button asks for is done when the page
// under way is set and the panel is free: while its refresh has not begun
// the page is given up for the one asked for, and so are its grays.
//
// The viewer keeps where each page it has gone through begins, as a byte of
// a paragraph's text, so a place stays good in any face and size. A change
// of size or face sets the page shown again from where it began, in the
// new faces, and keeps where the pages before it began. Going back shows a
// page that began in other faces or another size from where it began, set
// in the faces now in use, and sets the pages after it again from its end.
// So going forward from any page neither passes over text nor shows any
// twice. A page begins with the line that holds its first byte, which in
// other faces may begin a few words earlier. For each page shown, a line
// of log text says which page it was, counted from the first page of the
// text, and how long each part of showing it took.
//
// The memory for the glyphs of a page, a band, the breaker and the
// setter is taken from the heap at Start(): about 51 KB for the X4's
// panel, most of it the glyphs. A paragraph being set is kept as well, its
// text and its lines.
class TextViewer final : public Screen, private layout::GlyphSink {
 public:
  static constexpr std::string_view kTextPath = "/layout/paragraphs.txt";

  enum class State : std::uint8_t {
    kNotStarted,
    kReady,
    kFailed,  // The image is not one, the panel failed, or there was no memory.
    kAsleep,
  };

  // The space left round the text, in pixels.
  static constexpr std::uint16_t kMargin = 24;
  // Rows of the panel made and written at a time, and the most glyphs of a
  // page that are placed.
  static constexpr std::size_t kBandRows = GlyphPanel::kBandRows;
  static constexpr std::size_t kMostGlyphs = GlyphPanel::kMostGlyphs;
  // The most bytes of a paragraph that are set.
  static constexpr std::size_t kMostParagraphBytes = 65536;
  // Bytes of the file gone through at a step.
  static constexpr std::size_t kReadBytes = 256;
  // What a hyphen costs, as the layout check has it.
  static constexpr std::uint32_t kHyphenPenalty = 12100;
  // How long Tick() works before it returns.
  static constexpr std::uint64_t kSliceUs = 20'000;

  // A glyph of the page.
  using Placed = GlyphPanel::Placed;

  // The pages a tour shows in each face at each size.
  static constexpr std::size_t kTourPages = 2;

  // `fonts` has the bytes of the fonts image (draw/font.h), and
  // `defaultLanguage` is the tag of the reader's default language; both
  // have to outlast the viewer.
  TextViewer(core::Display& display, core::Clock& clock, core::Storage& storage, core::TraceStream& stream,
             core::ByteMap& fonts, std::string_view defaultLanguage);
  ~TextViewer() override;
  TextViewer(const TextViewer&) = delete;
  TextViewer& operator=(const TextViewer&) = delete;

  // Has the viewer go through the text by itself, for timing it on a device
  // with nobody at the buttons: from the image's smallest size to its
  // largest, kTourPages pages in the serif or the sans and then as many in
  // the other, if the image has both at that size; a line says when it is
  // done, and the buttons are then as they always are. Call before Start().
  void Tour() noexcept { tour_ = true; }
  bool TourDone() const noexcept { return tourDone_; }

  void Start() noexcept override;
  void OnInput(const core::InputEvent& event) noexcept override;
  void Tick() noexcept override;
  void Sleep() noexcept override;
  bool Resting() const noexcept override { return state_ == State::kAsleep || state_ == State::kFailed; }
  bool WorkWaiting() const noexcept override;

  State CurrentState() const noexcept { return state_; }
  // The page on the panel or on its way, counted from 0 for the first page
  // of the text; a change of size or face keeps the number of the page
  // shown. And how many pages have been fully shown.
  std::size_t Page() const noexcept { return page_; }
  std::size_t Shown() const noexcept { return shown_; }
  // The sizes the image has, and the one text is set in.
  const std::vector<std::uint16_t>& Sizes() const noexcept { return sizes_; }
  std::uint16_t Size() const noexcept { return sizes_.empty() ? 0 : sizes_[sizeIndex_]; }
  draw::FaceRole Role() const noexcept { return role_; }
  // Whether the page last set is the last of the text.
  bool AtEnd() const noexcept { return atEnd_; }
  // Whether the page last shown had its gray pass.
  bool GrayShown() const noexcept { return panel_.GrayShown(); }
  // The page last set: its glyphs, how many lines they are, and its size.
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

  // One paragraph, read and set.
  struct Paragraph {
    std::uint32_t offset = 0;  // Where it begins in the file,
    std::uint32_t next = 0;    // and where the one after it is looked for.
    bool found = false;        // False at the end of the text.
    std::string text;
    std::vector<std::pair<std::uint32_t, std::uint16_t>> styles;  // From which byte, which style.
    std::vector<std::uint32_t> breaks;                            // Where the text ends a line.
    std::vector<layout::TextLine> lines;
  };

  class LineKeeper final : public layout::TextLineSink {
   public:
    void OnLine(const layout::TextLine& line) noexcept override;
    std::vector<layout::TextLine>* into = nullptr;
  };

  enum class Phase : std::uint8_t {
    kIdle,
    kSetting,  // A page being set: its glyphs placed.
    kShowing,  // The panel being shown it.
  };

  // What a paragraph is having done to it, on the way to a page.
  enum class Making : std::uint8_t {
    kFinding,    // Its place in the file looked for.
    kReading,    // Its bytes read.
    kFeeding,    // Its text given to the setter.
    kFinishing,  // The setter giving out the last lines.
    kPlacing,    // Its lines put on the page.
  };

  // What a button asked for, to be done when it can be.
  enum class Asked : std::uint8_t { kNothing, kNext, kPrevious, kSize, kFace };

  // Sets the faces in use from the role and the size: gives up those held,
  // and with them the glyphs of the page set in them, and holds these.
  void UseFaces() noexcept;
  // What a tour does when a page has been shown.
  void TourOn() noexcept;
  // Does what a button asked for, if it can be done from the page shown.
  // True if a page is now to be set.
  bool TakeAsked() noexcept;
  void BeginPage() noexcept;
  // One step of setting the page. True when the page is set.
  bool SetStep() noexcept;
  // Places the paragraph's lines from the one the page begins with.
  void BeginPlacing() noexcept;
  bool ReadStep() noexcept;  // True when the paragraph is read, or there is none.
  bool FeedStep() noexcept;  // True when it has all been given to the setter.
  void PageSet() noexcept;
  // Places `line` of the paragraph with its baseline `baseline` pixels down.
  void PlaceLine(const layout::TextLine& line, std::int32_t baseline) noexcept;
  // A glyph of the line being placed.
  void OnGlyph(const draw::Glyph& glyph, std::int32_t pen, std::int32_t rise) noexcept override;
  // Plain text has nothing under or through it.
  void OnStep(const layout::GlyphSink::Step& /*step*/) noexcept override {}
  void Finished() noexcept;
  void Fail() noexcept;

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

  // The text, and where the pages gone through begin.
  std::array<std::uint8_t, 4096> fileBuffer_{};
  core::BlockFile file_{fileBuffer_};
  std::vector<Place> pages_;
  std::size_t page_ = 0;
  // The first of pages_ that was set in the faces now in use. The places
  // before it are where pages began in other faces or sizes.
  std::size_t fresh_ = 0;
  std::size_t shown_ = 0;
  bool atEnd_ = false;

  // The paragraph being set, and how far that has gone.
  Paragraph paragraph_;
  bool paragraphSet_ = false;
  Making making_ = Making::kFinding;
  std::uint16_t readStyle_ = 0;
  bool readLineHasText_ = false;
  bool readLineBegun_ = false;
  bool readCrWaiting_ = false;
  std::size_t feedAt_ = 0;
  std::size_t feedStyleAt_ = 0;
  std::size_t feedBreakAt_ = 0;
  std::uint16_t feedStyle_ = 0;

  // The page being set, and the line of the paragraph to be placed next.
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

  // The page's glyphs and the panel, and what says where a line's go.
  GlyphPanel panel_;
  layout::LinePlacer placer_;

  // How long setting the page took.
  std::uint64_t setUs_ = 0;
};

}  // namespace bn::reader
