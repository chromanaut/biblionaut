#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>

#include "core/clock.h"
#include "core/display.h"
#include "draw/font.h"

namespace bn::reader {

// A page as a list of its glyphs, and the showing of it on the panel: what
// the viewers that set text in a fonts image's faces have in common
// (reader/text_viewer.h, reader/book_viewer.h).
//
// No picture of the page is kept. Whoever sets a page places its glyphs
// here, each with where on the page its picture goes; and the panel's rows
// are made from that list a band of kBandRows at a time, turned the way the
// device is held to be read (core::Display::ReadingTurn()), with the darker
// ink where two glyphs meet. A page of more than kMostGlyphs has the rest
// left out, and LeftOut() says how many.
//
// A glyph's pixel has one of four levels of ink. On a panel that shows four
// levels (core::Display::Levels()), such as the X4's, a page is shown first
// in black and white, every pixel with any ink black, by a full refresh the
// first time and a half refresh after; then the bands are made again as
// marks of the pixels with one level of ink and with two, and the gray pass
// (core::Display::StartGrayRefresh()) makes those light and dark gray. The
// drive voltages stay up from the one refresh to the other. On a panel that
// shows two, a pixel with two or three levels of ink is black, and there is
// no gray pass.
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
// Nothing here waits. Tick() writes bands until a time it is given and
// returns, and says when the page is shown. The memory for the list and the
// bands is taken from the heap at Start(): about 42 KB for the X4's panel,
// most of it the list.
class GlyphPanel {
 public:
  // Rows of the panel made and written at a time.
  static constexpr std::size_t kBandRows = 16;
  // The most glyphs of a page that are placed.
  static constexpr std::size_t kMostGlyphs = 3072;
  // A panel still busy after this long is taken to have failed.
  static constexpr std::uint64_t kGiveUpUs = 20'000'000;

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
    kWorking,  // Bands were written, and there are more to write.
    kWaiting,  // The panel is busy with a refresh.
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
  // Glyphs there was no room in the list for.
  std::size_t LeftOut() const noexcept { return leftOut_; }

  // Begins showing the page that is in the list.
  void Show(std::uint64_t now) noexcept;
  // Goes on with it: writes bands until `until`, or looks whether the panel
  // has finished a refresh. With `hurried`, a page shown in black and white
  // is left so, its grays given up, because something else is wanted.
  Turn Tick(std::uint64_t now, std::uint64_t until, bool hurried) noexcept;
  // A page's rows are being written for black and white: nothing of it is
  // on the panel yet, and it may be given up for another (Clear()).
  bool Writing() const noexcept { return phase_ == Phase::kWriting; }
  bool Idle() const noexcept { return phase_ == Phase::kIdle; }
  // There are bands to write now, without waiting for the panel.
  bool WorkWaiting() const noexcept { return phase_ == Phase::kWriting || phase_ == Phase::kGraying; }
  // Whether the panel is busy. One still busy kGiveUpUs after the last
  // thing asked of it has failed (Failed()).
  bool Busy(std::uint64_t now) noexcept;
  bool Failed() const noexcept { return phase_ == Phase::kFailed; }

  // Of the page last shown: whether it had its gray pass, why not if it had
  // a gray in it and was left in black and white, and how long each part
  // of showing it took.
  bool GrayShown() const noexcept { return grayShown_; }
  const char* GrayNote() const noexcept { return grayNote_; }
  std::uint64_t PlanesUs() const noexcept { return planesUs_; }
  std::uint64_t RefreshUs() const noexcept { return refreshUs_; }
  std::uint64_t GrayPlanesUs() const noexcept { return grayPlanesUs_; }
  std::uint64_t GrayPassUs() const noexcept { return grayPassUs_; }

 private:
  enum class Phase : std::uint8_t {
    kIdle,
    kWriting,         // The panel's rows being written, for black and white.
    kRefreshing,      // The panel showing them.
    kGraying,         // The marks of its grays being written.
    kGrayRefreshing,  // The gray pass.
    kFailed,
  };

  // Keeps a picture in the list, if any of it is on the page.
  void Keep(Placed placed, std::int32_t left, std::int32_t top) noexcept;
  // Makes the band of the panel's rows from `top`: the ink of each of its
  // pixels, from the page's glyphs. Returns how many rows it is.
  std::size_t MakeBand(std::size_t top) noexcept;
  // Writes bands for black and white, or the marks of the grays, until
  // `until`. True when the last is written; false, too, if the panel would
  // not take one, and then it has failed.
  bool WriteBands(bool grays, std::uint64_t until) noexcept;
  void StartRefresh(std::uint64_t now) noexcept;
  // Leaves the page in black and white, and says why.
  Turn WithoutGrays(const char* why, std::uint64_t now) noexcept;
  Turn Shown(std::uint64_t now) noexcept;

  core::Display& display_;
  core::Clock& clock_;
  const draw::FontImage& fonts_;

  Phase phase_ = Phase::kIdle;
  bool firstRefresh_ = true;
  bool grays_ = false;     // The panel shows four levels.
  bool graySeen_ = false;  // The page being written has a pixel that is to be gray.
  bool grayNext_ = false;  // A gray pass is to follow the refresh under way.
  bool grayShown_ = false;
  const char* grayNote_ = nullptr;
  std::uint64_t sinceUs_ = 0;  // When the last thing was asked of the panel.

  std::unique_ptr<Placed[]> placed_;
  std::span<const std::uint8_t> own_;
  std::size_t placedCount_ = 0;
  std::size_t leftOut_ = 0;

  // The panel's rows: a band's ink, two bits a pixel, and the two planes'
  // bits made from it.
  std::uint16_t pageWidth_ = 0;
  std::uint16_t pageHeight_ = 0;
  std::size_t inkRowBytes_ = 0;
  std::unique_ptr<std::uint8_t[]> ink_;
  std::unique_ptr<std::uint8_t[]> bits_;
  std::unique_ptr<std::uint8_t[]> gray_;
  std::size_t bandTop_ = 0;

  std::uint64_t planesUs_ = 0;
  std::uint64_t refreshUs_ = 0;
  std::uint64_t grayPlanesUs_ = 0;
  std::uint64_t grayPassUs_ = 0;
};

}  // namespace bn::reader
