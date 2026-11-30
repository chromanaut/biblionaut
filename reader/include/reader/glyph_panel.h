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
#include "hw/plane_controller.h"

namespace bn::reader {

// A page as a list of its glyphs, and the showing of it on the panel: what
// the viewers that set text in a fonts image's faces have in common
// (reader/text_viewer.h, reader/book_viewer.h).
//
// No picture of the page is kept. Whoever sets a page places its glyphs
// here, each with where on the page its picture goes; and the panel's rows
// are made from that list a band of kBandRows at a time, turned the way the
// device is held to be read (hw::PlaneController::ReadingTurn()), with the darker
// ink where two glyphs meet. A page of more than kMostGlyphs has the rest
// left out, and LeftOut() says how many.
//
// A glyph's pixel has one of four levels of ink. On a panel that shows four
// levels (hw::PlaneController::Levels()), such as the X4's, a page is shown first
// in black and white, every pixel with any ink black; then the bands are
// made again as marks of the pixels with one level of ink and with two, and
// the gray pass (hw::PlaneController::StartGrayRefresh()) makes those light and
// dark gray. The drive voltages stay up from the one refresh to the other.
// On a panel that shows two, a pixel with two or three levels of ink is
// black, and there is no gray pass.
//
// The refresh that shows a page in black and white is a full one the first
// time. A page turned (Change::kTurn) is shown by a fast refresh, for which
// only the new-image plane is written and only the pixels that change are
// driven; but every kHalfEvery-th page turned, and a page shown anew
// (Change::kAnew: another chapter, another book), by a half refresh, which
// clears the little ghosting each fast refresh leaves. For a half or full
// refresh both planes are written.
//
// A fast refresh is right only if the old-image plane holds what the panel
// shows, in black and white (core/display.h). After a refresh with the
// drive voltages kept up it does, on any panel. The gray pass leaves its
// marks in the planes instead; and on a panel that swaps its planes
// (hw::PlaneController::PlanesKept()), switching the voltages off after a fast
// refresh can leave the old-image plane a page behind. So, once a page is on the panel and the panel is at
// rest, the old-image plane is written again with the page in black and
// white wherever it may not hold it, from the page's list while it is still
// here; that is part of showing the page. A page shown with that not done
// (one given up or emptied part of the way through it) is shown by a half
// refresh.
//
// The pictures are read from the fonts image when a band is made, so the
// faces a page's glyphs are of have to stay held until the page is shown or
// given up (draw::FontImage::Hold()); a glyph whose face is not is left
// out of the band. A picture that is no glyph of the image, such as a
// large letter filled from its outline (draw/letter.h), is placed from
// bytes its owner keeps (UseOwnPictures(), PlaceOwn()), drawn as a glyph's
// picture is, and these too have to stay as they are until the page is
// shown or given up.
//
// A picture of the page that is no glyph, such as a book's, is placed as a
// box (PlacePicture()) whose rows its owner gives as they are wanted
// (PictureRows), each pixel's ink as a glyph's is; nothing of it is kept
// here. Its rows are asked for in the order of the page's, from its first,
// each once as the page is written in black and white, once more as its
// grays are, and once more if the old-image plane is written again after
// it. So a page with a picture is written in bands of the page's rows, from
// its top: on a panel turned a quarter, such as the X4's, a band of
// kBandRows of them is a window of the panel two bytes wide and its height,
// which costs about 0.16 ms more to write than its bytes as part of whole
// rows (hw::PlaneController::WriteWindow()); a page with none is written in bands
// of the panel's rows, as they lie.
//
// Nothing here waits. Tick() writes bands until a time it is given and
// returns, and says when the page is shown. The memory for the list and the
// bands is taken from the heap at Start(): about 42 KB for the X4's panel,
// most of it the list, and a row of a picture as wide as the page.
class GlyphPanel {
 public:
  // Rows of the panel made and written at a time.
  static constexpr std::size_t kBandRows = 16;
  // The most glyphs of a page that are placed.
  static constexpr std::size_t kMostGlyphs = 3072;
  // The most pictures of a page that are placed.
  static constexpr std::size_t kMostPictures = 8;
  // A panel still busy after this long is taken to have failed.
  static constexpr std::uint64_t kGiveUpUs = 20'000'000;
  // Of the pages turned, every one this many after a half or full refresh
  // is shown by a half refresh, the rest by fast ones: LightPoint's
  // cadence, to be set by eye on the panel.
  static constexpr std::uint32_t kHalfEvery = 15;

  // How the page to be shown follows the one on the panel.
  enum class Change : std::uint8_t {
    kTurn,  // The page after it or the one before: by a fast refresh, as a rule.
    kAnew,  // Anything else, such as another chapter or book: by a half refresh.
  };

  // The press of a button a page was asked for by: when the button went
  // down, on the clock this is given, and which it was. No time, no press.
  struct Press {
    std::uint64_t atUs = 0;
    core::Button button = core::Button::kDown;
  };

  // Gives the rows of the pictures placed on a page, as the bands are made.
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
    kWorking,  // Bands were written, and there are more to write (of the page,
               // its grays, or the old-image plane after it).
    kWaiting,  // The panel is busy with a refresh.
    kShown,    // The page is on the panel: said once, and then it is idle.
    kFailed,   // The panel failed, and nothing more is done.
  };

  // `fonts` is the image the glyphs placed are of. All three outlast this.
  GlyphPanel(hw::PlaneController& display, core::Clock& clock, const draw::FontImage& fonts) noexcept;

  // Starts the panel and takes the memory. False if the panel would not
  // start or there was no memory, and then nothing else here is to be used.
  [[nodiscard]] bool Start() noexcept;

  // How wide and high a page is, as it is read.
  std::uint16_t PageWidth() const noexcept { return pageWidth_; }
  std::uint16_t PageHeight() const noexcept { return pageHeight_; }

  // Empties the list. A page being written is given up.
  void Clear() noexcept;
  // Gives up a page being written, and keeps the list: the page may be
  // shown again from it (Show()).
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
  // (press_to_shown).
  void Show(std::uint64_t now, Change change, Press press) noexcept;
  void Show(std::uint64_t now, Change change) noexcept { Show(now, change, Press{}); }
  // Goes on with it: writes bands until `until`, or looks whether the panel
  // has finished a refresh. With `hurried`, a page shown in black and white
  // is left so, its grays given up, because something else is wanted.
  Turn Tick(std::uint64_t now, std::uint64_t until, bool hurried) noexcept;
  // A page's rows are being written for black and white: nothing of it is
  // on the panel yet, and it may be given up for another (Clear()).
  bool Writing() const noexcept { return phase_ == Phase::kWriting; }
  bool Idle() const noexcept { return phase_ == Phase::kIdle; }
  // There are bands to write now, without waiting for the panel.
  bool WorkWaiting() const noexcept {
    return phase_ == Phase::kWriting || phase_ == Phase::kGraying || phase_ == Phase::kOldPlane;
  }
  // Whether the panel is busy. One still busy kGiveUpUs after the last
  // thing asked of it has failed (Failed()).
  bool Busy(std::uint64_t now) noexcept;
  bool Failed() const noexcept { return phase_ == Phase::kFailed; }

  // Of the page last shown: the refresh that showed it in black and white,
  // and its name ("fast refresh", and so on); whether it had its gray pass,
  // and why not if it had a gray in it and was left in black and white; and
  // how long each part of showing it took, the old-image plane written again
  // after it among them (0 if it was not).
  core::RefreshMode Mode() const noexcept { return mode_; }
  const char* RefreshName() const noexcept;
  bool GrayShown() const noexcept { return grayShown_; }
  bool OldPlaneWritten() const noexcept { return oldPlaneWritten_; }
  const char* GrayNote() const noexcept { return grayNote_; }
  std::uint64_t PlanesUs() const noexcept { return planesUs_; }
  std::uint64_t RefreshUs() const noexcept { return refreshUs_; }
  std::uint64_t GrayPlanesUs() const noexcept { return grayPlanesUs_; }
  std::uint64_t GrayPassUs() const noexcept { return grayPassUs_; }
  std::uint64_t OldPlaneUs() const noexcept { return oldPlaneUs_; }
  // Of a page asked for by a press: from the press to its refresh being
  // started, and to the page being on the panel in black and white, as this
  // saw it (at most a turn of the loop after the panel was done). 0 without
  // a press.
  std::uint64_t PressToRefreshUs() const noexcept { return pressToRefreshUs_; }
  std::uint64_t PressToShownUs() const noexcept { return pressToShownUs_; }

 private:
  enum class Phase : std::uint8_t {
    kIdle,
    kWriting,         // The panel's rows being written, for black and white.
    kRefreshing,      // The panel showing them.
    kGraying,         // The marks of its grays being written.
    kGrayRefreshing,  // The gray pass.
    kOldPlane,        // The old-image plane being written again, the page shown.
    kFailed,
  };

  // What a band is written as, and into which planes.
  enum class Bands : std::uint8_t {
    kBoth,      // The page in black and white, into both planes.
    kNew,       // The same, into the new-image plane only.
    kOld,       // The same, into the old-image plane only.
    kGrayMarks  // The marks of its grays, into both.
  };

  // A picture placed on the page.
  struct Box {
    std::uint32_t index = 0;
    std::int32_t left = 0;
    std::int32_t top = 0;
    std::uint16_t width = 0;
    std::uint16_t height = 0;
  };

  // A band: the window of the panel it is, and the part of the page that
  // window shows, from x0 to x1 across and y0 to y1 down.
  struct Band {
    hw::DisplayWindow window;
    std::int32_t x0 = 0;
    std::int32_t x1 = 0;
    std::int32_t y0 = 0;
    std::int32_t y1 = 0;
  };

  // Keeps a picture in the list, if any of it is on the page.
  void Keep(Placed placed, std::int32_t left, std::int32_t top) noexcept;
  // How many bands the page is written in, and the one written `index`th.
  std::size_t BandCount() const noexcept;
  Band BandAt(std::size_t index) const noexcept;
  // Makes `band`: the ink of each of its pixels, from the page's glyphs
  // and pictures, a row of the window after another.
  void MakeBand(const Band& band) noexcept;
  // Puts `ink` at the pixel of the page `x` across and `y` down, which
  // lies in `band`, where it is darker than what is there.
  void PutInk(const Band& band, std::int32_t x, std::int32_t y, std::uint32_t ink) noexcept;
  // Writes bands as `bands` says until `until`. True when the last is
  // written; false, too, if the panel would not take one, and then it has
  // failed.
  bool WriteBands(Bands bands, std::uint64_t until) noexcept;
  void StartRefresh(std::uint64_t now) noexcept;
  // The drive voltages have been switched off, or are to be at the end of
  // the refresh under way.
  void PoweringOff() noexcept;
  // Leaves the page in black and white, and says why.
  Turn WithoutGrays(const char* why, std::uint64_t now) noexcept;
  // The page is on the panel: the old-image plane is written again if it
  // may not hold it, and then it is shown.
  Turn OnThePanel(std::uint64_t now) noexcept;
  Turn Shown(std::uint64_t now) noexcept;

  hw::PlaneController& display_;
  core::Clock& clock_;
  const draw::FontImage& fonts_;

  Phase phase_ = Phase::kIdle;
  bool firstRefresh_ = true;
  bool grays_ = false;     // The panel shows four levels.
  bool graySeen_ = false;  // The page being written has a pixel that is to be gray.
  bool grayNext_ = false;  // A gray pass is to follow the refresh under way.
  bool grayShown_ = false;
  bool oldPlaneWritten_ = false;
  const char* grayNote_ = nullptr;
  std::uint64_t sinceUs_ = 0;  // When the last thing was asked of the panel.
  // The old-image plane holds what the panel shows, in black and white.
  bool oldKnown_ = false;
  // A fast refresh has been made since the drive voltages came on.
  bool fastPowered_ = false;
  bool fast_ = false;            // The page being shown is to be shown by a fast refresh.
  std::uint32_t sinceHalf_ = 0;  // Pages shown by fast refreshes since the last half or full one.
  core::RefreshMode mode_ = core::RefreshMode::kFull;
  Press press_;

  std::unique_ptr<Placed[]> placed_;
  std::span<const std::uint8_t> own_;
  std::size_t placedCount_ = 0;
  std::size_t leftOut_ = 0;

  PictureRows* pictureRows_ = nullptr;
  std::array<Box, kMostPictures> boxes_{};
  std::size_t pictureCount_ = 0;
  std::unique_ptr<std::uint8_t[]> pictureRow_;  // A row of a picture's ink, as wide as the page.

  // A band's ink, two bits a pixel, a row of its window after another, and
  // the two planes' bits made from it.
  std::uint16_t pageWidth_ = 0;
  std::uint16_t pageHeight_ = 0;
  std::size_t inkRowBytes_ = 0;  // Of the band being made.
  std::unique_ptr<std::uint8_t[]> ink_;
  std::unique_ptr<std::uint8_t[]> bits_;
  std::unique_ptr<std::uint8_t[]> gray_;
  std::size_t band_ = 0;  // The next band to be written.

  std::uint64_t planesUs_ = 0;
  std::uint64_t refreshUs_ = 0;
  std::uint64_t grayPlanesUs_ = 0;
  std::uint64_t grayPassUs_ = 0;
  std::uint64_t oldPlaneUs_ = 0;
  std::uint64_t pressToRefreshUs_ = 0;
  std::uint64_t pressToShownUs_ = 0;
};

}  // namespace bn::reader
