#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>

#include "core/clock.h"
#include "core/display.h"
#include "core/input.h"
#include "draw/font.h"

namespace bn::reader {

// A page as a list of its glyphs, and the showing of it on the panel: what
// the viewers that set text in a fonts image's faces have in common
// (reader/text_viewer.h, reader/book_viewer.h).
//
// No picture of the page is kept. Whoever sets a page places its glyphs
// here, each with where on the page its picture goes; and the panel is
// given the page as a picture of four levels (core::PanelPicture) whose
// strips are made from that list as the panel asks for them, kBandRows of
// the panel's rows at a time, turned the way the device is held to be read
// (core::Display::ReadingTurn()), with the darker ink where two glyphs
// meet. A page of more than kMostGlyphs has the rest left out, and
// LeftOut() says how many.
//
// A glyph's pixel has one of four levels of ink, 0 for paper to 3 for
// black, and is that level of gray on the panel: the panel shows a page of
// four levels in its own (core/display.h). On a panel of four levels, such
// as the X4's, that is a refresh in black and white and then a gray pass,
// the strips asked for again; on one of two, a pixel with two or three
// levels of ink is black.
//
// A page can be written into the panel ahead of its showing (Prepare(),
// core::Display::Prepare()) while no page is being shown, so that showing
// it as a page turned starts its refresh at once: only a page the cadence
// below would show by a fast refresh. To the panel, a page written ahead
// is the picture it was written as until it is shown; the list changed
// before then is given as another picture, which the panel writes as any.
//
// The refresh that shows a page is a full one the first time. A page
// turned (Change::kTurn) is shown by a fast refresh, which drives only the
// pixels that change; but every kHalfEvery-th page turned, and a page shown
// anew (Change::kAnew: another chapter, another book), by a half refresh,
// which clears the little ghosting each fast refresh leaves. Where the
// panel could not make a fast refresh right, it makes a half one, and that
// counts as one here. The drive voltages are switched off as each page is
// shown.
//
// The panel may ask for the page's strips again after it is shown, to write
// it once more for a fast refresh to follow; so the page is being shown,
// and its list is not changed, until Tick() says it is shown. Changing the
// list before then (Clear(), Place(), PlaceOwn(), PlacePicture()) lets the
// page go: nothing more is asked of it, and the page after it is shown by a
// half refresh where a fast one would not be right.
//
// The pictures are read from the fonts image when a strip is made, so the
// faces a page's glyphs are of have to stay held until the page is shown or
// given up (draw::FontImage::Hold()); a glyph whose face is not is left
// out of the strip. A picture that is no glyph of the image, such as a
// large letter filled from its outline (draw/letter.h), is placed from
// bytes its owner keeps (UseOwnPictures(), PlaceOwn()), drawn as a glyph's
// picture is, and these too have to stay as they are until the page is
// shown or given up.
//
// A picture of the page that is no glyph, such as a book's, is placed as a
// box (PlacePicture()) whose rows its owner gives as they are wanted
// (PictureRows), each pixel's ink as a glyph's is; nothing of it is kept
// here. Its rows are asked for in the order of the page's, from its first,
// each once each time the panel asks for the page's strips. So a page with
// a picture is given in strips of the page's rows, from its top: on a panel
// turned a quarter, such as the X4's, a strip of kBandRows of them is a
// rectangle of the panel 16 columns wide and its height, which costs about
// 0.16 ms more to write than its bytes as part of whole rows
// (hw::PlaneController::WriteWindow()); a page with none is given in strips
// of the panel's rows, as they lie.
//
// Nothing here waits. Tick() gives the panel a turn until a time it is
// given and returns, and says when the page is shown. The memory for the
// list and a strip is taken from the heap at Start(): about 40 KB for the
// X4's panel, most of it the list, and a row of a picture as wide as the
// page.
class GlyphPanel {
 public:
  // Rows of the panel made at a time.
  static constexpr std::size_t kBandRows = 16;
  // The most glyphs of a page that are placed.
  static constexpr std::size_t kMostGlyphs = 3072;
  // The most pictures of a page that are placed.
  static constexpr std::size_t kMostPictures = 8;
  // Of the pages turned, every one this many after a half or full refresh
  // is shown by a half refresh, the rest by fast ones: LightPoint's
  // cadence, to be set by eye on the panel.
  static constexpr std::uint32_t kHalfEvery = 15;

  // How the page to be shown follows the one on the panel.
  enum class Change : std::uint8_t {
    kTurn,  // The page after it or the one before: by a fast refresh, as a rule.
    kAnew,  // Anything else, such as another chapter or book: by a half refresh.
  };

  // What a page was asked for by: the press of a button, when the button
  // went down, on the clock this is given, and which it was; or, `asked`,
  // no button, and when it was asked for, as a tour asks for its pages. No
  // time, nothing.
  struct Press {
    std::uint64_t atUs = 0;
    core::Button button = core::Button::kDown;
    bool asked = false;
  };

  // Gives the rows of the pictures placed on a page, as the strips are made.
  class PictureRows {
   public:
    // Row `y` of picture `index`, as it was placed (PlacePicture()), from
    // the picture's top: into `ink`, which is as wide as the picture, a
    // byte a pixel, its ink from 0 (paper) to 3 (black). False if it cannot
    // be had, and then the row is left paper.
    [[nodiscard]] virtual bool Row(std::uint32_t index, std::uint32_t y, std::span<std::uint8_t> ink) noexcept = 0;

   protected:
    ~PictureRows() = default;  // Never destroyed through the interface.
  };

  // A glyph of the page: where its picture's top left corner goes, in the
  // page's pixels, the picture's size, and where the picture is: in the
  // fonts image, or among the pictures its owner keeps.
  struct Placed {
    std::int16_t x = 0;
    std::int16_t y = 0;
    std::uint8_t width = 0;
    std::uint8_t height = 0;
    bool own = false;
    std::uint32_t picture = 0;
  };

  // What a turn came to.
  enum class Turn : std::uint8_t {
    kIdle,     // No page is being shown.
    kWorking,  // The panel has strips of the page to write now.
    kWaiting,  // The panel is busy with a refresh, or with what came before.
    kShown,    // The page is on the panel: said once, and then it is idle.
    kFailed,   // The panel failed, and nothing more is done.
  };

  // `fonts` is the image the glyphs placed are of. All three outlast this.
  GlyphPanel(core::Display& display, core::Clock& clock, const draw::FontImage& fonts) noexcept;

  // Starts the panel and takes the memory. False if the panel would not
  // start or there was no memory, and then nothing else here is to be used.
  [[nodiscard]] bool Start() noexcept;

  // How wide and high a page is, as it is read.
  std::uint16_t PageWidth() const noexcept { return pageWidth_; }
  std::uint16_t PageHeight() const noexcept { return pageHeight_; }

  // Empties the list. A page being shown is let go.
  void Clear() noexcept;
  // GiveBackMemory() frees the list, its bands and a row of a picture. It
  // empties the list and lets go of a page being shown, as Clear() does.
  // The caller waits until the panel is not writing a page from the list
  // (Writing()); a page whose refresh has started finishes without it. The
  // panel can place or show nothing until TakeMemoryBack() allocates the
  // memory again, which returns false if the allocation fails. The panel
  // also forgets the own pictures (UseOwnPictures()), which the caller gives
  // again.
  void GiveBackMemory() noexcept;
  [[nodiscard]] bool TakeMemoryBack() noexcept;
  // Gives up a page being written, before its refresh, and keeps the list:
  // the page may be shown again from it (Show()).
  void GiveUp() noexcept;
  // Places `glyph` with the pen `pen` pixels from the page's left edge and
  // its baseline `baseline` pixels down. One with no picture, or none of it
  // on the page, is not kept.
  void Place(const draw::Glyph& glyph, std::int32_t pen, std::int32_t baseline) noexcept;
  // The bytes the pictures placed by PlaceOwn() are in, which outlast their
  // use here.
  void UseOwnPictures(std::span<const std::uint8_t> pictures) noexcept { own_ = pictures; }
  // Places a picture of those bytes, `at` bytes into them, written as a
  // glyph's is and `width` by `height`, with its top left corner `left`
  // pixels from the page's left edge and `top` down. One with nothing to
  // draw, or none of it on the page, is not kept.
  void PlaceOwn(std::uint32_t at, std::uint8_t width, std::uint8_t height, std::int32_t left,
                std::int32_t top) noexcept;
  std::span<const Placed> Glyphs() const noexcept { return {placed_.get(), placedCount_}; }

  // Who gives the rows of the pictures placed. It outlasts their use here.
  void UsePictureRows(PictureRows* rows) noexcept { pictureRows_ = rows; }
  // Places the picture its owner calls `index`, `width` by `height`, with
  // its top left corner `left` pixels from the page's left edge and `top`
  // down. False, keeping nothing, if no one gives pictures' rows, the page
  // has kMostPictures already, or the picture has no pixels or is wider
  // than the page; true, keeping nothing, if none of it is on the page.
  [[nodiscard]] bool PlacePicture(std::uint32_t index, std::int32_t left, std::int32_t top, std::uint16_t width,
                                  std::uint16_t height) noexcept;
  // How many pictures are placed.
  std::size_t Pictures() const noexcept { return pictureCount_; }
  // Glyphs there was no room in the list for.
  std::size_t LeftOut() const noexcept { return leftOut_; }

  // Begins showing the page that is in the list: `change` says how it
  // follows the page on the panel, and `press` what it was asked for by. Of
  // a press, the trace has the span from it to the refresh started
  // (press_to_refresh) and to the page on the panel in black and white
  // (press_to_shown); of a page asked for by no button, the same from when
  // it was asked for (asked_to_refresh, asked_to_shown).
  void Show(Change change, Press press) noexcept;
  void Show(Change change) noexcept { Show(change, Press{}); }
  // Writes the page in the list into the panel ahead of its showing, so
  // that Show() of it as a page turned starts the refresh at once: if no
  // page is being shown, the next page turned would be shown by a fast
  // refresh, and the panel takes it. Its strips are written in the turns
  // after (Tick(), WorkWaiting()), and Show() while they are carries on
  // from them. True if the panel took it.
  [[nodiscard]] bool Prepare() noexcept;
  // Whether the page in the list has been given to the panel to write ahead,
  // and has not changed or been shown since.
  bool Prepared() const noexcept { return prepared_; }
  // Goes on with it: gives the panel a turn until `until`, or until it has
  // nothing to do but wait. With `hurried`, a page shown in black and white
  // is left so, its grays given up, because something else is wanted.
  Turn Tick(std::uint64_t until, bool hurried) noexcept;
  // A page is on its way to the panel and its refresh has not started:
  // nothing of it is shown yet, and it may be given up for another
  // (GiveUp(), Clear()).
  bool Writing() const noexcept;
  bool Idle() const noexcept { return phase_ == Phase::kIdle; }
  // The panel is writing a page ahead of its showing, and nothing else:
  // nothing is shown meanwhile, and the list changed stops it.
  bool WritingAhead() const noexcept { return phase_ == Phase::kPreparing; }
  // The panel has strips of the page to write now, without waiting for
  // anything.
  bool WorkWaiting() const noexcept;
  // Gives the panel a turn until `until`, a step of it at the least, for
  // what it has in hand, such as switching off after a page given up, and
  // says whether it is still busy. One that never finishes fails
  // (Failed()).
  bool Busy(std::uint64_t until) noexcept;
  bool Failed() const noexcept { return phase_ == Phase::kFailed; }

  // Of the page last shown: the refresh that showed it in black and white,
  // and its name ("fast refresh", and so on); whether it had its gray pass,
  // and why not if it had a gray in it and was left in black and white; and
  // how long each part of showing it took, its being written again into the
  // old-image plane after it among them (0 if it was not).
  core::RefreshMode Mode() const noexcept { return mode_; }
  const char* RefreshName() const noexcept;
  bool GrayShown() const noexcept { return report_.grays; }
  bool OldPlaneWritten() const noexcept { return report_.settled; }
  const char* GrayNote() const noexcept { return report_.graysLeftOut ? "something else was asked for" : nullptr; }
  std::uint64_t PlanesUs() const noexcept { return report_.writeUs; }
  std::uint64_t RefreshUs() const noexcept { return report_.refreshUs; }
  std::uint64_t GrayPlanesUs() const noexcept { return report_.grayWriteUs; }
  std::uint64_t GrayPassUs() const noexcept { return report_.grayPassUs; }
  std::uint64_t OldPlaneUs() const noexcept { return report_.settleUs; }
  // Of a page asked for by a press, or asked for at a time by no button:
  // from then to its refresh being started, and to the page being on the
  // panel in black and white. 0 without either.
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

  // The page, as the panel is given it.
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

  // Keeps a picture in the list, if any of it is on the page.
  void Keep(Placed placed, std::int32_t left, std::int32_t top) noexcept;
  // The list is to change: a page being shown is let go.
  void LetGo() noexcept;
  // The list changes: a page being shown is let go, and a page written
  // ahead is no longer the list, which is given as the other picture.
  void Changing() noexcept;
  Page& CurrentPage() noexcept { return pages_[pageAt_]; }
  // How many bands the page is given in, and the one given `index`th.
  std::size_t BandCount() const noexcept;
  Band BandAt(std::size_t index) const noexcept;
  // Makes `band`: the ink of each of its pixels, from the page's glyphs
  // and pictures, a row of the band after another, and then each pixel's
  // level, which is its ink taken from 3.
  void MakeBand(const Band& band) noexcept;
  // Puts the ink of the page's pixels `y` down from `x0` across to before
  // `x1`, all of which lie in `band`, inkAt(x) each, where it is darker
  // than what is there. Where the first lies in the band is found once,
  // and each after it is a step on from the one before.
  template <typename InkAt>
  void PutRow(const Band& band, std::int32_t x0, std::int32_t x1, std::int32_t y, InkAt inkAt) noexcept;
  // Gives the panel the page, if it is free.
  void Hand() noexcept;
  // The page is shown.
  Turn Shown() noexcept;

  core::Display& display_;
  core::Clock& clock_;
  const draw::FontImage& fonts_;
  // The page as one picture or the other: the other once the list changes
  // after it was written ahead, which the panel knows it by.
  std::array<Page, 2> pages_{Page{*this}, Page{*this}};
  std::size_t pageAt_ = 0;
  bool prepared_ = false;  // The page given to the panel to write ahead, not yet shown.

  Phase phase_ = Phase::kIdle;
  bool refreshStarted_ = false;  // Of the page being shown.
  bool firstRefresh_ = true;
  core::RefreshMode asked_ = core::RefreshMode::kFull;  // The refresh the page being shown is asked for by.
  std::uint32_t sinceHalf_ = 0;  // Pages shown by fast refreshes since the last half or full one.
  core::RefreshMode mode_ = core::RefreshMode::kFull;
  core::ShowReport report_;
  Press press_;

  std::unique_ptr<Placed[]> placed_;
  std::span<const std::uint8_t> own_;
  std::size_t placedCount_ = 0;
  std::size_t leftOut_ = 0;

  PictureRows* pictureRows_ = nullptr;
  std::array<Box, kMostPictures> boxes_{};
  std::size_t pictureCount_ = 0;
  std::unique_ptr<std::uint8_t[]> pictureRow_;  // A row of a picture's ink, as wide as the page.

  // A band's ink, and then its levels, two bits a pixel, a row of it after
  // another.
  // The panel's size and turn, as Start() found them.
  core::DisplaySize size_{};
  core::PanelTurn turn_ = core::PanelTurn::kNone;
  std::uint16_t pageWidth_ = 0;
  std::uint16_t pageHeight_ = 0;
  std::size_t inkRowBytes_ = 0;  // Of the band being made.
  std::size_t inkBytes_ = 0;
  std::unique_ptr<std::uint8_t[]> ink_;

  std::uint64_t pressToRefreshUs_ = 0;
  std::uint64_t pressToShownUs_ = 0;
};

}  // namespace bn::reader
