#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>

#include "core/clock.h"
#include "core/display.h"
#include "core/input.h"
#include "draw/font.h"
#include "draw/page_ink.h"
#include "draw/picture_rows.h"

namespace bn::ui {

// A page as a list of its glyphs, and the code that shows it on the panel: what
// every screen that draws text in a fonts image's faces uses
// (docs/glyph-panel.md).
//
// This class keeps no picture of the page. The code that lays out a page places
// its glyphs here, each with the position of its picture on the page. The panel
// receives the page as a picture with four levels (core::PanelPicture), whose
// strips this class makes from that list as the panel requests them, kBandRows
// of the panel's rows at a time, rotated to the orientation in which the device
// is held for reading (core::Display::ReadingTurn()), with the darker ink where
// two glyphs overlap. On a page of more than kMostGlyphs glyphs, this class
// leaves out the rest, and LeftOut() returns how many. If a source borrows
// spare slots during resolution, later additions must fit below those bytes.
//
// A glyph's pixel has one of four levels of ink, from 0 for paper to 3 for
// black, and the panel shows it as that level of gray: the panel shows a page
// of four levels in its own levels (core/display.h). On a panel with four
// levels, such as the X4's, that is a refresh in black and white and then a
// gray pass, for which the panel requests the strips again; on a panel with
// two, a pixel with two or three levels of ink is black.
//
// While no page is being shown, the panel can write a page ahead of showing it
// (Prepare(), core::Display::Prepare()), so that when the page is shown, its
// refresh starts at once, whichever refresh the cadence below shows it with. A
// page shown while the panel is still writing it ahead is not written again:
// the panel continues from the strip it had reached. The panel treats a page
// written ahead as the picture it wrote until it shows that page; if the list
// changes before then, this class passes the list as another picture, which the
// panel writes like any other.
//
// The first page is shown with a full refresh, or with a half one where the owner
// says that the panel holds a whole picture (StartWithHalfRefresh()). After the
// panel fails and starts again (StartAgain()), it may hold part of a picture, and
// the next page has a full refresh. A page turned (Change::kTurn) is
// shown with a fast refresh, which drives only the pixels that change. Every
// kHalfEvery-th page turned, and a page shown anew (Change::kAnew: another
// chapter, another book), is shown with a half refresh instead, which clears
// the slight ghosting that each fast refresh leaves. A page shown again with more
// on it (Change::kMore) is not another page turned: this class does not count it,
// and leaves a half refresh that is due to the next page. Where the panel could not
// make a fast refresh correctly, it makes a half refresh, and this class counts
// it as one. This class has the panel switch the drive voltages off as soon as
// each page is shown.
//
// The panel may request the page's strips again after it is shown, to write the
// page once more so that a fast refresh can follow. So the page is still being
// shown, and its list must not change, until Tick() reports that it is shown.
// Changing the list before then (Clear(), or anything that places something)
// abandons the page: the panel requests nothing more of it, and shows the page
// after it with a half refresh where a fast one would not be correct.
//
// This class reads the glyphs' pictures from the fonts image when it makes a
// strip, so the faces of a page's glyphs must stay held until the page is shown
// or abandoned (draw::FontImage::Hold()); a glyph whose face is not held is
// left out of the strip. A bitmap that is not a glyph of the image, such as a
// large letter filled from its outline (draw/letter.h), is placed from memory
// that the caller keeps (UseBitmaps(), PlaceBitmap()), and drawn as a glyph is.
// That memory too must stay unchanged until the page is shown or abandoned.
//
// The list also holds rectangles, which need no picture and no bytes of their
// owner's: a rectangle filled with one level of ink (PlaceInk()), as a line, a
// bar and a block are; and a rectangle in which everything placed before it is
// inverted (Invert()), so that black text on paper becomes paper-colored text
// on black. What is placed in an inverted rectangle afterward is not inverted,
// and neither are the pictures below. The list keeps a rectangle in pieces of
// at most 255 by 255 pixels, each of which takes the room of a glyph.
//
// A picture on the page that is not a glyph, such as a book's picture, is
// placed as a box (PlacePicture()) whose rows its owner supplies as they are
// needed (draw::PictureRows), with each pixel's ink as a glyph's; this class keeps
// none of it. It requests the picture's rows in the order of the page's rows,
// from the first, each once every time the panel requests the page's strips. So
// it passes a page with a picture in strips of the page's rows, from its top.
// On a panel rotated a quarter turn, such as the X4's, a strip of kBandRows of
// those rows is a rectangle of the panel 16 columns wide and the panel's full
// height, which costs about 0.16 ms more to write than the same bytes as part
// of whole rows (hw::PlaneController::WriteWindow()). It passes a page with no
// picture in strips of the panel's rows, as they lie.
//
// Nothing here waits. Tick() runs the panel's work until a given time,
// returns, and reports when the page is shown. Start() allocates the memory for
// the list and a strip, about 40 KB for the X4's panel, most of it the list,
// and a row of a picture as wide as the page.
class GlyphPanel {
 public:
  // Rows of the panel made at a time.
  static constexpr std::size_t kBandRows = draw::kPageBandRows;
  // The most glyphs of a page that this class places.
  static constexpr std::size_t kMostGlyphs = 3072;
  // The most pictures of a page that this class places.
  static constexpr std::size_t kMostPictures = draw::kMostPagePictures;
  // Of the pages turned, the one this many after a half or full refresh is
  // shown with a half refresh, and the rest with fast ones: LightPoint's
  // cadence, to be tuned by eye on the panel.
  static constexpr std::uint32_t kHalfEvery = 15;

  // How the page to be shown follows the one on the panel.
  enum class Change : std::uint8_t {
    kTurn,  // The page after it or the one before: with a fast refresh, as a rule.
    kMore,  // The same page with more on it, such as covers: with a fast refresh.
    kAnew,  // Anything else, such as another chapter or book: with a half refresh.
  };

  // What requested a page: the press of a button, with when the button went
  // down, on the clock this class is given, and which button it was; or, with
  // `asked`, no button, and when the page was requested, as a tour requests its
  // pages. With no time, this class records nothing.
  struct Press {
    std::uint64_t atUs = 0;
    core::Button button = core::Button::kDown;
    bool asked = false;
  };

  // A rectangle of the page, in the page's pixels.
  struct Area {
    std::int32_t left = 0;
    std::int32_t top = 0;
    std::int32_t width = 0;
    std::int32_t height = 0;
  };

  // The level of ink that is black.
  static constexpr std::uint8_t kBlack = 3;

  // A glyph of the page, a bitmap, or a piece of a rectangle: what it is, where
  // its top left corner goes, in the page's pixels, and its size. `picture` is
  // where the pixels of a glyph begin in the fonts image, or those of a bitmap
  // in the memory for bitmaps. `ink` is the level of a piece of ink.
  struct Placed {
    enum class Kind : std::uint8_t {
      kGlyph,   // A glyph of the fonts image.
      kStored,  // A glyph supplied by a separate source.
      kBitmap,  // A bitmap that the caller keeps.
      kSpare,   // A bitmap in the unused end of this page's placement list.
      kInk,     // A piece of a rectangle of ink.
      kInvert,  // A piece of an inverted rectangle.
    };
    std::int16_t x = 0;
    std::int16_t y = 0;
    std::uint8_t width = 0;
    std::uint8_t height = 0;
    Kind kind = Kind::kGlyph;
    std::uint8_t ink = 0;
    std::uint32_t picture = 0;

    bool operator==(const Placed&) const noexcept = default;
  };
  // The list is most of the panel's memory.
  static_assert(sizeof(Placed) == 12);

  // Before the first strip of a new page, a source may replace kGlyph
  // pictures by kStored handles. Leave a glyph alone for the image to
  // supply it. The source must keep every handle readable until Clear(),
  // including through preparation, changes to the list and the gray pass.
  class GlyphSource {
   public:
    // A measured face can share one blank picture among all its glyphs.
    // Keep a source handle while we still know the face and glyph index.
    // Return nullopt for the usual image offset. Resolve receives these
    // handles as kStored and must make their pictures ready before drawing.
    virtual std::optional<std::uint32_t> Handle(const draw::Glyph&) noexcept { return std::nullopt; }
    virtual void Resolve(const draw::FontImage& fonts, std::span<Placed> page) noexcept = 0;
    // An unavailable or short picture draws a box at its measured position.
    virtual std::span<const std::uint8_t> Picture(std::uint32_t handle) const noexcept = 0;

    // The panel allows one step per turn while it waits for a refresh.
    // A prepared page may never be shown. Clear can discard unfinished work.
    virtual bool WorkWaiting() const noexcept { return false; }
    virtual void Step() noexcept {}
    virtual void Clear() noexcept {}
    // Called after Clear when the viewer needs the page memory back for import.
    virtual void GiveBackMemory() noexcept {}

   protected:
    // During Handle and Resolve. The panel protects these bytes through
    // subsequent changes to the list and both passes, until Clear.
    draw::PageInk& SpareInk() noexcept { return spare_; }
    // In Resolve, the prefix placed by the reader before its page chrome
    // or controls. Other screens have no such prefix.
    std::size_t PageTextCount() const noexcept { return textCount_; }
    ~GlyphSource() = default;

   private:
    friend class GlyphPanel;
    draw::PageInk spare_;
    std::size_t textCount_ = 0;
  };
  // Set once before the first page. The source outlives the panel.
  void UseGlyphSource(GlyphSource& source) noexcept { source_ = &source; }
  // Lends the glyph source the unused end of the placement list, for glyphs'
  // pictures (GlyphSource::SpareInk()), and keeps room for `reserved` more
  // placements. A shaper draws all of a word's glyphs before the caller places
  // the first of them, so it calls this with the most placements that the word
  // can need. Lends nothing if the list has no room for them. The shaper ends the
  // loan, by offering SpareInk() nothing, before the caller places the glyphs.
  void OfferSpare(std::size_t reserved) noexcept;

  // Mark the end of the page content before adding the interface.
  void EndPageText() noexcept {
    if (source_) {
      source_->textCount_ = placedCount_;
    }
  }

  // The result of a turn.
  enum class Turn : std::uint8_t {
    kIdle,     // No page is being shown.
    kWorking,  // The panel has strips to write or the glyph source has done work.
    kWaiting,  // The panel is busy with a refresh, or with what came before.
    kShown,    // The page is on the panel: returned once, and then kIdle.
    kFailed,   // The panel failed, and this class does nothing more until StartAgain().
  };

  // `fonts` is the image the placed glyphs come from. All three outlive this.
  GlyphPanel(core::Display& display, core::Clock& clock, const draw::FontImage& fonts) noexcept;

  // Limit the placement list before Start() on devices with a small heap.
  // The same limit applies after giving the list up for import.
  void LimitPlacements(std::size_t count) noexcept {
    if (pageWidth_ == 0 && count > 0 && count < placementLimit_) {
      placementLimit_ = count;
    }
  }

  // Starts the panel and allocates the memory. False if the panel did not start
  // or there was no memory, and then the caller must use nothing else here.
  [[nodiscard]] bool Start() noexcept;
  // Starts the panel again after it failed (Failed()), and keeps the memory and
  // the list. The panel may show part of a page, so the first page shown after
  // it is shown with a full refresh. False if the panel did not start, and then
  // it stays failed.
  [[nodiscard]] bool StartAgain() noexcept;
  // Has a half refresh show the first page, in place of a full one. For a run that
  // finds a whole picture on the panel, as after sleep. Call before the first page.
  void StartWithHalfRefresh() noexcept { firstMode_ = core::RefreshMode::kHalf; }

  // The width and height of a page, in the orientation in which it is read.
  std::uint16_t PageWidth() const noexcept { return pageWidth_; }
  std::uint16_t PageHeight() const noexcept { return pageHeight_; }

  // How many pixels to leave at each side of a band to clear the rounded
  // corners. The band starts at `top` in reading orientation and spans
  // `height` rows. Only rows on the page count. This never clips drawing.
  std::int32_t SafeHorizontalInset(std::int32_t top, std::int32_t height) const noexcept;

  // Empties the list, and abandons a page being shown.
  void Clear() noexcept;
  // GiveBackMemory() frees the list, its bands and a row of a picture. It
  // empties the list and abandons a page being shown, as Clear() does. The
  // caller waits until the panel is not writing a page from the list
  // (Writing()); a page whose refresh has started finishes without it. This
  // class can place or show nothing until TakeMemoryBack() allocates the memory
  // again; TakeMemoryBack() returns false if the allocation fails.
  // GiveBackMemory() also forgets the memory for bitmaps, which the caller
  // passes again (UseBitmaps()).
  void GiveBackMemory() noexcept;
  [[nodiscard]] bool TakeMemoryBack() noexcept;
  // Abandons a page being written, before its refresh, and keeps the list, from
  // which the page can be shown again (Show()).
  void GiveUp() noexcept;
  // Places `glyph` with the pen `pen` pixels from the page's left edge and its
  // baseline `baseline` pixels down. Does not keep a glyph with no picture, or
  // with none of it on the page.
  void Place(const draw::Glyph& glyph, std::int32_t pen, std::int32_t baseline) noexcept;
  // The memory that holds the bitmaps for PlaceBitmap(). It must outlive its
  // use here.
  void UseBitmaps(std::span<const std::uint8_t> bitmaps) noexcept { bitmaps_ = bitmaps; }
  // Places the bitmap that begins `at` bytes into that memory. It has the
  // format of a glyph's picture, and is `width` by `height` pixels. Its top left
  // corner goes `left` pixels from the page's left edge and `top` down. Does not
  // keep a bitmap with nothing to draw, or with none of it on the page.
  void PlaceBitmap(std::uint32_t at, std::uint8_t width, std::uint8_t height, std::int32_t left,
                   std::int32_t top) noexcept;
  // Takes `bytes` for bitmaps from the unused end of the placement list, and
  // keeps room for `placements` more. The bytes stay taken until Clear(). Returns
  // an empty span if there is too little room, or no glyph source.
  // PlaceSpare() places one bitmap from those bytes, as PlaceBitmap() does.
  std::span<std::uint8_t> TakeSpare(std::size_t bytes, std::size_t placements) noexcept;
  void PlaceSpare(std::span<const std::uint8_t> picture, std::uint8_t width, std::uint8_t height, std::int32_t left,
                  std::int32_t top) noexcept;
  // Fills `area` with `ink`, a level from 1 to kBlack, where what is there is
  // not darker. Does not keep a part of it that is off the page.
  void PlaceInk(const Area& area, std::uint8_t ink = kBlack) noexcept;
  // Inverts `area`: each pixel's ink, as what has been placed so far leaves
  // it, becomes kBlack less that ink. Inverting the same pixels again restores
  // them.
  void Invert(const Area& area) noexcept;
  std::span<const Placed> Glyphs() const noexcept { return {placed_.get(), placedCount_}; }

  // The object that supplies the pictures' rows. It outlives their use here.
  void UsePictureRows(draw::PictureRows* rows) noexcept { pictureRows_ = rows; }
  // Places the picture its owner calls `index`, `width` by `height`, with its
  // top left corner `left` pixels from the page's left edge and `top` down.
  // False, keeping nothing, if nothing supplies the pictures' rows, the page
  // has kMostPictures already, or the picture has no pixels or is wider than
  // the page; true, keeping nothing, if none of it is on the page.
  [[nodiscard]] bool PlacePicture(std::uint32_t index, std::int32_t left, std::int32_t top, std::uint16_t width,
                                  std::uint16_t height) noexcept;
  // How many pictures are placed.
  std::size_t Pictures() const noexcept { return pictureCount_; }
  // Leaves out of the page every glyph that reaches row `top` or below it,
  // and the rows of each rectangle and each picture from `top` down, so that
  // only what is placed after this shows from that row down. A rectangle or a
  // picture that begins at `top` or below it is left out whole.
  void LeaveOutFrom(std::int32_t top) noexcept;
  // Marks the glyphs from number `first` of the list (Glyphs()) to its end as
  // passing: they show something that stops being true while the page stays on
  // the panel, such as the battery's charge. LeaveOutPassing() leaves them out
  // of the page, and does nothing where none are marked. The list remembers the
  // last glyphs marked, until Clear() or LeaveOutFrom().
  void MarkPassing(std::size_t first) noexcept;
  void LeaveOutPassing() noexcept;
  // The number of glyphs, and of pieces of rectangles, for which the list had
  // no room.
  std::size_t LeftOut() const noexcept { return leftOut_; }

  // Begins showing the page in the list: `change` states how it follows the
  // page on the panel, and `press` what requested it. For a press, the trace
  // records the spans from the press to the start of the refresh
  // (press_to_refresh) and to the page being on the panel in black and white
  // (press_to_shown); for a page that no button requested, the same spans from
  // when it was requested (asked_to_refresh, asked_to_shown).
  void Show(Change change, Press press) noexcept;
  void Show(Change change) noexcept { Show(change, Press{}); }
  // Writes the page in the list into the panel ahead of showing it, so that
  // Show() of it starts the refresh at once, as a page turned or anew. It does
  // so only if a page has been shown, none is being shown, and the panel
  // accepts it. The panel writes its strips in the following turns (Tick(),
  // WorkWaiting()). A Show() of the page while the panel writes them continues
  // that writing, and the refresh starts once the last strip is written. True
  // if the panel accepted it.
  [[nodiscard]] bool Prepare() noexcept;
  // Whether the page in the list has been given to the panel to write ahead,
  // and has not changed or been shown since.
  bool Prepared() const noexcept { return prepared_; }
  // Continues showing the page: runs the panel's work until `until`, or until
  // it has nothing to do but wait. With `hurried`, the panel leaves a page that
  // it has shown in black and white as it is, and skips its grays, because
  // something else is wanted.
  Turn Tick(std::uint64_t until, bool hurried) noexcept;
  // A page is on its way to the panel and its refresh has not started: none of
  // it is shown yet, and it can be abandoned for another (GiveUp(), Clear()).
  bool Writing() const noexcept;
  bool Idle() const noexcept { return phase_ == Phase::kIdle; }
  // The panel is writing a page ahead of showing it, and doing nothing else: it
  // shows nothing meanwhile, and a change to the list stops the writing.
  bool WritingAhead() const noexcept { return phase_ == Phase::kPreparing; }
  // The panel or glyph source has work it can do without waiting.
  bool WorkWaiting() const noexcept;
  // Runs the panel's work until `until`, at least one step, for the work it
  // has in progress, such as switching off after an abandoned page, and returns
  // whether it is still busy. A panel that never finishes fails (Failed()).
  bool Busy(std::uint64_t until) noexcept;
  bool Failed() const noexcept { return phase_ == Phase::kFailed; }

  // For the page last shown: the refresh that showed it in black and white, and
  // its name ("fast refresh", and so on); whether it had its gray pass, and why
  // not if it had a gray in it and stayed black and white; and how long each
  // part of showing it took, including writing it again into the old-image
  // plane afterward (0 if the panel did not).
  core::RefreshMode Mode() const noexcept { return mode_; }
  const char* RefreshName() const noexcept;
  bool GrayShown() const noexcept { return report_.grays; }
  bool OldPlaneWritten() const noexcept { return report_.settled; }
  const char* GrayNote() const noexcept { return report_.graysLeftOut ? "something else was requested" : nullptr; }
  std::uint64_t PlanesUs() const noexcept { return report_.writeUs; }
  std::uint64_t RefreshUs() const noexcept { return report_.refreshUs; }
  std::uint64_t GrayPlanesUs() const noexcept { return report_.grayWriteUs; }
  std::uint64_t GrayPassUs() const noexcept { return report_.grayPassUs; }
  std::uint64_t OldPlaneUs() const noexcept { return report_.settleUs; }
  // For a page that a press requested, or that no button requested at a given
  // time: the time from then to the start of its refresh, and to the page being
  // on the panel in black and white. 0 without either.
  std::uint64_t PressToRefreshUs() const noexcept { return pressToRefreshUs_; }
  std::uint64_t PressToShownUs() const noexcept { return pressToShownUs_; }

 private:
  enum class Phase : std::uint8_t {
    kIdle,
    kAsked,      // Show() was called while the panel was busy with what came before.
    kShowing,    // The panel has the page.
    kPreparing,  // The panel is writing the page ahead of its showing.
    kFailed,
  };

  // The page, in the form in which the panel receives it.
  class Page final : public core::PanelPicture {
   public:
    explicit Page(GlyphPanel& owner) noexcept : owner_(owner) {}
    std::uint32_t Levels() const noexcept override { return 4; }
    std::size_t StripCount() const noexcept override { return owner_.BandCount(); }
    core::PanelRect StripRect(std::size_t index) const noexcept override { return owner_.BandAt(index).rect; }
    std::span<const std::uint8_t> Strip(std::size_t index) noexcept override;
    void RefreshStarted() noexcept override;
    void OnThePanel() noexcept override;

   private:
    GlyphPanel& owner_;
  };

  // A picture placed on the page.
  struct Box {
    std::uint32_t index = 0;
    std::int32_t left = 0;
    std::int32_t top = 0;
    std::uint16_t width = 0;
    std::uint16_t height = 0;
  };

  // A band: the rectangle of the panel it is, and the part of the page it
  // shows, from x0 to x1 across and y0 to y1 down.
  struct Band {
    core::PanelRect rect;
    std::int32_t x0 = 0;
    std::int32_t x1 = 0;
    std::int32_t y0 = 0;
    std::int32_t y1 = 0;
  };

  // Keeps a picture or a piece of a rectangle in the list, if any of it is on
  // the page.
  void Keep(Placed placed, std::int32_t left, std::int32_t top) noexcept;
  // Keeps the part of `area` that is on the page, in as many pieces as it
  // takes, none of which overlap.
  void KeepArea(const Area& area, Placed::Kind kind, std::uint8_t ink) noexcept;
  // The list is about to change: abandons a page being shown.
  void LetGo() noexcept;
  // The list changes: abandons a page being shown; and if a page was written
  // ahead, the list no longer matches it, so this class passes the list as the
  // other picture.
  void Changing() noexcept;
  Page& CurrentPage() noexcept { return pages_[pageAt_]; }
  // How many bands the panel receives the page in, and band `index` of them.
  std::size_t BandCount() const noexcept;
  Band BandAt(std::size_t index) const noexcept;
  // Makes `band`: the level of each of its pixels, one row of the band after
  // another. The band starts as paper, and the page's glyphs, rectangles and
  // pictures then put their ink in it. A pixel's level is 3 minus its ink.
  void MakeBand(const Band& band) noexcept;
  // Puts the ink inkAt(x) of each of the page's pixels in row `y`, from `x0` up
  // to but not including `x1`, all of which lie in `band`, over the level that
  // is there: the pixel's level becomes over(there, ink). Where inkAt() returns
  // 0, it leaves the pixel as it is. It finds where the first pixel lies in the
  // band once, and each pixel after it is one step on from the one before.
  template <typename InkAt, typename Over>
  void PutRow(const Band& band, std::int32_t x0, std::int32_t x1, std::int32_t y, InkAt inkAt, Over over) noexcept;
  // Passes the page to the panel, if the panel is free, or if `ahead`, the page
  // is the one the panel is writing ahead, which the panel accepts while busy.
  void Hand(bool ahead = false) noexcept;
  // The page is shown.
  Turn Shown() noexcept;

  core::Display& display_;
  core::Clock& clock_;
  void ResolveGlyphs() noexcept;
  const draw::FontImage& fonts_;
  GlyphSource* source_ = nullptr;
  bool resolved_ = false;
  // The page as one picture or the other. This class switches to the other once
  // the list changes after the page was written ahead, since the panel
  // identifies a page by its picture.
  std::array<Page, 2> pages_{Page{*this}, Page{*this}};
  std::size_t pageAt_ = 0;
  bool prepared_ = false;  // The page given to the panel to write ahead, not yet shown.

  Phase phase_ = Phase::kIdle;
  bool refreshStarted_ = false;  // Of the page being shown.
  bool firstRefresh_ = true;
  core::RefreshMode firstMode_ = core::RefreshMode::kFull;  // The refresh for that first page.
  core::RefreshMode asked_ = core::RefreshMode::kFull;      // The refresh requested for the page being shown.
  // How the page being shown follows the one before it.
  Change change_ = Change::kTurn;
  std::uint32_t sinceHalf_ = 0;  // Pages turned with fast refreshes since the last half or full one.
  core::RefreshMode mode_ = core::RefreshMode::kFull;
  core::ShowReport report_;
  Press press_;

  std::size_t placementLimit_ = kMostGlyphs;
  std::unique_ptr<Placed[]> placed_;
  std::span<const std::uint8_t> bitmaps_;
  std::size_t placedCount_ = 0;
  // The glyphs marked as passing, up to but not including passingTo_.
  std::size_t passingFrom_ = 0;
  std::size_t passingTo_ = 0;
  std::size_t leftOut_ = 0;

  draw::PictureRows* pictureRows_ = nullptr;
  std::array<Box, kMostPictures> boxes_{};
  std::size_t pictureCount_ = 0;
  std::unique_ptr<std::uint8_t[]> pictureRow_;  // A row of a picture's ink, as wide as the page.

  // A band's levels, two bits per pixel, one row after another.
  // The panel's size and turn, as Start() found them.
  core::DisplaySize size_{};
  core::PanelTurn turn_ = core::PanelTurn::kNone;
  std::uint16_t pageWidth_ = 0;
  std::uint16_t pageHeight_ = 0;
  std::size_t bandRowBytes_ = 0;  // Of the band being made.
  std::size_t bandBytes_ = 0;
  std::unique_ptr<std::uint8_t[]> band_;

  std::uint64_t pressToRefreshUs_ = 0;
  std::uint64_t pressToShownUs_ = 0;
};

}  // namespace bn::ui
