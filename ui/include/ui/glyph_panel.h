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
#include "ui/ink_band.h"

namespace bn::ui {

// Holds one page as a list of glyphs, rectangles, and pictures, and shows it on
// the e-ink panel. It draws the page from the list in bands of kBandRows rows,
// each when the panel requests it, so it needs no bitmap of the whole page.
// docs/glyph-panel.md explains how.
//
// Call Start(). For each page, call Clear(), place its content, call Show(),
// and then call Tick() until it returns kShown. Nothing here waits for the
// panel.
//
// The panel can request each band more than once. Until Tick() returns kShown,
// keep the faces of the glyphs held (draw::FontImage::Hold()), the memory for
// bitmaps unchanged, and the pictures' rows available. A call that changes the
// list before then abandons the page.
//
// A page has four levels of ink, from 0 for paper to 3 for black. If two things
// overlap, the panel shows the darker ink.
class GlyphPanel {
 public:
  // The number of rows in a band.
  static constexpr std::size_t kBandRows = draw::kPageBandRows;
  // The most entries in the list: glyphs, bitmaps, and pieces of rectangles.
  static constexpr std::size_t kMostGlyphs = 3072;
  // The most pictures on a page.
  static constexpr std::size_t kMostPictures = draw::kMostPagePictures;
  // A half refresh shows every kHalfEvery-th page turned since the last half or
  // full refresh. Fast refreshes show the others. Judge a new value by eye, by
  // the ghosting on the panel.
  static constexpr std::uint32_t kHalfEvery = 15;

  // How the page in the list follows the page on the panel.
  enum class Change : std::uint8_t {
    kTurn,  // The next or the previous page: a fast refresh, and a half one every kHalfEvery pages.
    kMore,  // The same page with more on it, such as covers: a fast refresh.
    kAnew,  // Anything else, such as another chapter or book: a half refresh.
  };

  // The source of a request for a page, for the trace and the times below. `atUs`
  // is when the button went down, on the clock that the constructor received. If
  // `asked` is true, no button requested the page (a tour did, for example), and
  // `atUs` is the time of the request. If `atUs` is 0, this class measures
  // nothing.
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

  // An entry of the list. `x` and `y` are its top left corner on the page.
  // `picture` is where its bitmap begins: an offset in the fonts image, in the
  // caller's memory for bitmaps, or in the list, or a source's handle. `ink` is
  // the level of a kInk piece.
  struct Placed {
    enum class Kind : std::uint8_t {
      kGlyph,   // A glyph of the fonts image.
      kStored,  // A glyph whose bitmap the GlyphSource supplies.
      kBitmap,  // A bitmap in the caller's memory (UseBitmaps()).
      kSpare,   // A bitmap in the unused end of the list (TakeSpare()).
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
  // The list is most of this class's memory.
  static_assert(sizeof(Placed) == 12);

  // Supplies the bitmaps of glyphs that are not in the fonts image, each
  // through a handle that the source chooses. Every bitmap must stay readable
  // until the panel calls Clear(), even if the list changes.
  class GlyphSource {
   public:
    // Place() calls this for each glyph that has a bitmap. Returns a handle, or
    // nullopt to draw the bitmap in the fonts image. Only this call receives
    // the glyph's face and index, which the source needs if a face gives all of
    // its glyphs the same blank bitmap.
    virtual std::optional<std::uint32_t> Handle(const draw::Glyph&) noexcept { return std::nullopt; }
    // Makes the bitmaps of all kStored entries of `page` ready. It can also
    // turn a kGlyph entry into a kStored one. The panel calls this before it
    // draws the first band of a page or of a changed list.
    virtual void Resolve(const draw::FontImage& fonts, std::span<Placed> page) noexcept = 0;
    // Returns the bitmap of a handle. If it is too short or empty, the panel
    // draws a hollow box of the glyph's size.
    virtual std::span<const std::uint8_t> Picture(std::uint32_t handle) const noexcept = 0;

    // Work that can wait until the page's refresh has started. Tick() runs one
    // Step() per call while it waits for the refresh. Clear() can come before
    // that, because a page written ahead may never be shown.
    virtual bool WorkWaiting() const noexcept { return false; }
    virtual void Step() noexcept {}
    virtual void Clear() noexcept {}
    // The panel's GiveBackMemory() calls this after Clear().
    virtual void GiveBackMemory() noexcept {}

   protected:
    // The unused end of the list, from which the source can take bytes during
    // Handle() and Resolve(). The bytes stay in place until Clear().
    draw::PageInk& SpareInk() noexcept { return spare_; }
    // How many entries at the start of the list are the text of a book's page
    // (EndPageText()). It is 0 on other screens.
    std::size_t PageTextCount() const noexcept { return textCount_; }
    ~GlyphSource() = default;

   private:
    friend class GlyphPanel;
    draw::PageInk spare_;
    std::size_t textCount_ = 0;
  };
  // Call this at most once, before the first page. `source` must outlast this
  // object.
  void UseGlyphSource(GlyphSource& source) noexcept { source_ = &source; }
  // Lends the glyph source the unused end of the list
  // (GlyphSource::SpareInk()), except for `reserved` entries. Lends nothing if
  // the list has no room for them. A shaper draws all glyphs of a word before
  // the caller places the first one, so it reserves the most entries that the
  // word can need. It must end the loan, with SpareInk().Offer({}), before the
  // caller places the glyphs.
  void OfferSpare(std::size_t reserved) noexcept;

  // Marks the end of the page's text in the list. Call it before you place the
  // header, the footer, or controls.
  void EndPageText() noexcept {
    if (source_) {
      source_->textCount_ = placedCount_;
    }
  }

  // The result of Tick().
  enum class Turn : std::uint8_t {
    kIdle,     // There is no page to show.
    kWorking,  // The panel has bands to write, or the glyph source did a step.
    kWaiting,  // The panel is busy with a refresh, or with the previous page.
    kShown,    // The panel has finished with the page. Tick() returns this once, and then kIdle.
    kFailed,   // The panel failed. This class does nothing until StartAgain() succeeds.
  };

  // `fonts` is the image that holds the glyphs. All three must outlast this
  // object.
  GlyphPanel(core::Display& display, core::Clock& clock, const draw::FontImage& fonts) noexcept;

  // Limits the list to `count` entries, on a device with a small heap. Has no
  // effect after Start(), or if `count` is zero or not below the present limit.
  void LimitPlacements(std::size_t count) noexcept {
    if (pageWidth_ == 0 && count > 0 && count < placementLimit_) {
      placementLimit_ = count;
    }
  }

  // Starts the panel and allocates the memory. Returns false if the panel did
  // not start, or if there is too little memory. Do not use this object then.
  [[nodiscard]] bool Start() noexcept;
  // Starts the panel again after it failed (Failed()), and keeps the memory and
  // the list. The next page has a full refresh, because the panel may show part
  // of a page. Returns false if the panel did not start. Failed() is then still
  // true.
  [[nodiscard]] bool StartAgain() noexcept;
  // Makes the first page use a half refresh instead of a full one. Call this
  // before the first page if the panel shows a complete image, as it does after
  // sleep.
  void StartWithHalfRefresh() noexcept { firstMode_ = core::RefreshMode::kHalf; }

  // The size of a page in pixels, in reading orientation.
  std::uint16_t PageWidth() const noexcept { return pageWidth_; }
  std::uint16_t PageHeight() const noexcept { return pageHeight_; }

  // Returns how many pixels to leave free on each side of `height` rows from
  // `top` on, so that rounded corners do not cut off their content. Rows off
  // the page do not count. This class does not clip what the caller places.
  std::int32_t SafeHorizontalInset(std::int32_t top, std::int32_t height) const noexcept;

  // Empties the list. Like every change to the list, this abandons a page that
  // the panel has not finished with. If the refresh of that page has not
  // started, the panel does not show it.
  void Clear() noexcept;
  // GiveBackMemory() calls Clear(), and then frees the list, the band, and the
  // row of a picture. If Writing() is true, the panel then does not show the
  // page, so first wait until Writing() is false. A refresh that has started
  // finishes without the memory.
  // This also forgets the memory for bitmaps, so call UseBitmaps() again.
  //
  // TakeMemoryBack() allocates the memory again, and returns false if that
  // fails. Until it succeeds, this class cannot show a page.
  void GiveBackMemory() noexcept;
  [[nodiscard]] bool TakeMemoryBack() noexcept;
  // Abandons the page if its refresh has not started. Keeps the list, so Show()
  // can show the page again.
  void GiveUp() noexcept;
  // Places `glyph` with the pen `pen` pixels from the left edge of the page and
  // the baseline `baseline` pixels from the top. Ignores a glyph that has no
  // ink or is completely off the page.
  void Place(const draw::Glyph& glyph, std::int32_t pen, std::int32_t baseline) noexcept;
  // Sets the memory that holds the bitmaps for PlaceBitmap().
  void UseBitmaps(std::span<const std::uint8_t> bitmaps) noexcept { bitmaps_ = bitmaps; }
  // Places the bitmap of `width` by `height` pixels that begins `at` bytes into
  // that memory, with its top left corner at `left`, `top`. It has the format
  // of a glyph's bitmap. Ignores a bitmap that is empty or completely off the
  // page.
  void PlaceBitmap(std::uint32_t at, std::uint8_t width, std::uint8_t height, std::int32_t left,
                   std::int32_t top) noexcept;
  // TakeSpare() takes `bytes` for bitmaps from the unused end of the list until
  // Clear(), and leaves room for `placements` more entries. Returns an empty
  // span if there is too little room, or no glyph source. PlaceSpare() places a
  // bitmap in those bytes, as PlaceBitmap() does.
  std::span<std::uint8_t> TakeSpare(std::size_t bytes, std::size_t placements) noexcept;
  void PlaceSpare(std::span<const std::uint8_t> picture, std::uint8_t width, std::uint8_t height, std::int32_t left,
                  std::int32_t top) noexcept;
  // Fills the part of `area` that is on the page with `ink`, a level from 1 to
  // kBlack.
  void PlaceInk(const Area& area, std::uint8_t ink = kBlack) noexcept;
  // Inverts the ink of everything in `area` that the caller has placed so far,
  // except pictures: ink i becomes kBlack - i.
  void Invert(const Area& area) noexcept;
  std::span<const Placed> Glyphs() const noexcept { return {placed_.get(), placedCount_}; }

  // Sets the object that supplies the rows of the pictures.
  void UsePictureRows(draw::PictureRows* rows) noexcept { pictureRows_ = rows; }
  // Places picture `index` of that object, `width` by `height` pixels, with its
  // top left corner at `left`, `top`. Returns false if there is no such object,
  // if the page has kMostPictures already, or if the picture is empty or wider
  // than the page. Returns true but places nothing if the picture is completely
  // off the page.
  [[nodiscard]] bool PlacePicture(std::uint32_t index, std::int32_t left, std::int32_t top, std::uint16_t width,
                                  std::uint16_t height) noexcept;
  // Returns the number of pictures on the page.
  std::size_t Pictures() const noexcept { return pictureCount_; }
  // Clears the page from row `top` down. Removes each glyph that reaches that
  // row or is below it, and cuts off rectangles and pictures there.
  void LeaveOutFrom(std::int32_t top) noexcept;
  // MarkPassing() marks the entries from number `first` of the list (Glyphs())
  // to its end. Mark what may become wrong while the page stays on the panel,
  // such as the battery's charge. LeaveOutPassing() removes the marked entries.
  // Only the last call to MarkPassing() counts, and Clear() and LeaveOutFrom()
  // drop the mark.
  void MarkPassing(std::size_t first) noexcept;
  void LeaveOutPassing() noexcept;
  // Returns how many entries did not fit in the list.
  std::size_t LeftOut() const noexcept { return leftOut_; }

  // Begins to show the page in the list. `change` is how it follows the page on
  // the panel, and `press` is what requested it. The trace records the time
  // from the press to the start of the refresh (press_to_refresh), and to the
  // moment when the panel shows the page in black and white (press_to_shown).
  // For a page that no button requested, the spans are asked_to_refresh and
  // asked_to_shown.
  void Show(Change change, Press press) noexcept;
  void Show(Change change) noexcept { Show(change, Press{}); }
  // Passes the page in the list to the panel, to write ahead of showing it.
  // Tick() does the writing, and a later Show() starts the refresh as soon as
  // the panel has written the last band. Returns false before the first page,
  // while the panel is busy with a page, or if the panel does not accept this
  // page.
  [[nodiscard]] bool Prepare() noexcept;
  // Returns whether the panel has accepted the page from Prepare(), and the
  // caller has neither changed nor shown the page since.
  bool Prepared() const noexcept { return prepared_; }
  // Runs the panel's work until `until`, or until the panel has to wait. If
  // `hurried` is true, the panel skips the grays of a page that it has shown in
  // black and white, so that it is free sooner.
  Turn Tick(std::uint64_t until, bool hurried) noexcept;
  // Returns whether the caller called Show() but the refresh has not started.
  // The caller can then still abandon the page (GiveUp(), Clear()).
  bool Writing() const noexcept;
  bool Idle() const noexcept { return phase_ == Phase::kIdle; }
  // Returns whether the panel is writing a page ahead. A change to the list
  // stops the writing.
  bool WritingAhead() const noexcept { return phase_ == Phase::kPreparing; }
  // Returns whether the panel or the glyph source has work that it can do
  // without waiting.
  bool WorkWaiting() const noexcept;
  // Runs the panel's work until `until`, and at least one step of it, without a
  // page to show: for example, to switch the panel off after an abandoned page.
  // Returns whether the panel is still busy. Check Failed() too.
  bool Busy(std::uint64_t until) noexcept;
  bool Failed() const noexcept { return phase_ == Phase::kFailed; }
  // Returns the time at which the panel showed the last page from Show() in
  // black and white, by the display's clock, or 0 if it has not shown that page
  // yet. The grays come later.
  std::uint64_t ShownAtUs() const noexcept { return refreshStarted_ ? display_.LastShow().shownAtUs : 0; }

  // These describe the last page shown. First the refresh that showed it in
  // black and white, and the name of that refresh ("fast refresh"). Then
  // whether the panel showed the page's grays and wrote the old-image plane
  // again, and why it skipped the grays. Then how long each part took, or 0 if
  // it did not happen.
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
  // The time from the press or request (Press::atUs) to the start of the
  // refresh, and to the moment when the panel shows the page in black and
  // white. 0 if Show() received no time.
  std::uint64_t PressToRefreshUs() const noexcept { return pressToRefreshUs_; }
  std::uint64_t PressToShownUs() const noexcept { return pressToShownUs_; }

 private:
  enum class Phase : std::uint8_t {
    kIdle,
    kAsked,      // The caller called Show(), and the panel is still busy with earlier work.
    kShowing,    // The panel has the page.
    kPreparing,  // The panel is writing the page ahead.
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
    core::StripBits WriteBits(std::size_t index, std::span<const core::PlaneStrip> planes) noexcept override;
    void RefreshStarted() noexcept override;
    void OnThePanel() noexcept override;

   private:
    GlyphPanel& owner_;
  };

  // A picture on the page.
  struct Box {
    std::uint32_t index = 0;
    std::int32_t left = 0;
    std::int32_t top = 0;
    std::uint16_t width = 0;
    std::uint16_t height = 0;
  };

  // A band: its rectangle on the panel, and the part of the page in it.
  struct Band {
    core::PanelRect rect;
    PageRect page;
  };

  // Adds `placed` to the list, if any of it is on the page.
  void Keep(Placed placed, std::int32_t left, std::int32_t top) noexcept;
  // Adds the part of `area` that is on the page, in pieces that do not overlap.
  void KeepArea(const Area& area, Placed::Kind kind, std::uint8_t ink) noexcept;
  // Abandons a page that the panel is showing or writing ahead.
  void LetGo() noexcept;
  // Call this before the list changes. Abandons the page, and, if the panel
  // wrote it ahead, switches to the other of the two pages_.
  void Changing() noexcept;
  Page& CurrentPage() noexcept { return pages_[pageAt_]; }
  // The number of bands in the page, and band `index` of them.
  std::size_t BandCount() const noexcept;
  Band BandAt(std::size_t index) const noexcept;
  // Draws the part of the page in `band`. The result uses the memory of ink_, so
  // it is valid only until the next call.
  InkBand DrawBand(const Band& band) noexcept;
  // Draws the rows of the pictures that are in `band`.
  void DrawPictures(const Band& band, InkBand& ink) noexcept;
  // Returns the bitmap of a placed glyph or bitmap. Returns an empty span if its
  // memory is no longer available, and nullopt if the glyph source cannot supply
  // it.
  std::optional<std::span<const std::uint8_t>> BitmapOf(const Placed& placed) const noexcept;
  // Allocates each part of the memory that is missing. Returns false if that
  // fails.
  bool Allocate() noexcept;
  // Passes the page to the panel if the panel is free, or if `ahead` is true:
  // the panel is then writing this page ahead, and accepts it while busy.
  void Hand(bool ahead = false) noexcept;
  // Ends the showing of a page, and keeps the panel's report of it.
  Turn Shown() noexcept;

  core::Display& display_;
  core::Clock& clock_;
  void ResolveGlyphs() noexcept;
  const draw::FontImage& fonts_;
  GlyphSource* source_ = nullptr;
  bool resolved_ = false;
  // The panel identifies a page that it wrote ahead by its core::PanelPicture
  // object. If the list changes after that, this class passes the other object,
  // so that the panel writes the changed page in full.
  std::array<Page, 2> pages_{Page{*this}, Page{*this}};
  std::size_t pageAt_ = 0;
  bool prepared_ = false;

  Phase phase_ = Phase::kIdle;
  bool refreshStarted_ = false;  // Of the page being shown.
  bool firstRefresh_ = true;
  core::RefreshMode firstMode_ = core::RefreshMode::kFull;  // The refresh for the first page.
  core::RefreshMode asked_ = core::RefreshMode::kFull;      // The refresh that Show() requested.
  Change change_ = Change::kTurn;
  std::uint32_t sinceHalf_ = 0;  // Pages turned with fast refreshes since the last half or full one.
  // The refresh that the panel made, which is half if a fast one would not have
  // been correct.
  core::RefreshMode mode_ = core::RefreshMode::kFull;
  core::ShowReport report_;
  Press press_;

  std::size_t placementLimit_ = kMostGlyphs;
  std::unique_ptr<Placed[]> placed_;
  std::span<const std::uint8_t> bitmaps_;
  std::size_t placedCount_ = 0;
  // The entries that MarkPassing() marked, up to but not including passingTo_.
  std::size_t passingFrom_ = 0;
  std::size_t passingTo_ = 0;
  std::size_t leftOut_ = 0;

  draw::PictureRows* pictureRows_ = nullptr;
  std::array<Box, kMostPictures> boxes_{};
  std::size_t pictureCount_ = 0;
  std::unique_ptr<std::uint8_t[]> pictureRow_;  // A row of a picture's ink, as wide as the page.

  // The panel's size and turn, as Start() read them.
  core::DisplaySize size_{};
  core::PanelTurn turn_ = core::PanelTurn::kNone;
  std::uint16_t pageWidth_ = 0;
  std::uint16_t pageHeight_ = 0;
  // The ink of a band (InkBand), and its levels. A panel that requests only bits
  // needs no levels, and levelBytes_ is then 0.
  std::size_t inkWords_ = 0;
  std::size_t levelBytes_ = 0;
  std::unique_ptr<std::uint32_t[]> ink_;
  std::unique_ptr<std::uint8_t[]> levels_;

  std::uint64_t pressToRefreshUs_ = 0;
  std::uint64_t pressToShownUs_ = 0;
};

}  // namespace bn::ui
