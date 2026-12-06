#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

// The e-ink panel, as the rest of the firmware sees it: something that
// shows pictures.
//
// A picture is not handed over whole. Whoever draws it gives it a strip at
// a time, as the panel asks (PanelPicture), and keeps nothing of it but
// what it draws from; there is no copy of the screen in the firmware's
// memory unless a panel's own port keeps one. How a picture gets onto the
// glass is the port's: a panel whose controller holds two planes of a bit a
// pixel (hw/plane_controller.h, through hw/plane_panel.h) asks for the
// strips once for black and white and again for the grays, and once more,
// after the picture is shown, where its controller needs the picture again
// before the next fast refresh; a panel kept in a frame of the firmware's
// own would ask once. Whoever draws knows none of that: it says what kind
// of refresh it wants, gives the strips when asked, and keeps the picture
// as it is until the panel says it is done with it (Display::Holding()).
//
// Pixels are in the panel's own orientation, which need not be the way the
// device is held: turning a page into the panel's strips is the drawing
// code's job (Display::ReadingTurn()).

namespace bn::core {

// How the panel gets from the picture it shows to the next.
enum class RefreshMode : std::uint8_t {
  // Every pixel is driven through black and white to its new value. The
  // slowest, and it flashes, but it leaves no trace of earlier pictures.
  kFull = 0,
  // A shortened form of the full refresh: quicker, still flashes, and
  // leaves next to nothing of earlier pictures.
  kHalf = 1,
  // Only the pixels that change are driven. Quick and without a flash,
  // but each one leaves a little ghosting behind, which a half or full
  // refresh clears.
  kFast = 2,
};

// How the panel's picture is turned, from the panel's own orientation, to
// stand the way a book is read on the device.
enum class PanelTurn : std::uint8_t {
  kNone = 0,
  kClockwise = 1,      // A quarter-turn clockwise.
  kHalf = 2,           // Upside down.
  kAnticlockwise = 3,  // A quarter-turn anticlockwise.
};

struct DisplaySize {
  std::uint16_t width;   // Pixels in a row.
  std::uint16_t height;  // Rows.

  // Bytes one row occupies at a bit a pixel.
  constexpr std::size_t RowBytes() const noexcept { return (static_cast<std::size_t>(width) + 7) / 8; }
};

// A rectangle of the panel, in its own pixels: `rows` rows from `firstRow`,
// and in each of them `columns` pixels from `firstColumn`.
struct PanelRect {
  std::uint16_t firstRow = 0;
  std::uint16_t rows = 0;
  std::uint16_t firstColumn = 0;
  std::uint16_t columns = 0;
};

// Bits a pixel of a picture in `levels` takes: 1 for 2 levels, 2 for 4 and
// 4 for 16. 0 for any other number, which no picture has.
constexpr std::uint32_t BitsPerPixel(std::uint32_t levels) noexcept {
  return levels == 2 ? 1 : levels == 4 ? 2 : levels == 16 ? 4 : 0;
}

// Bytes a row of `columns` pixels of a picture in `levels` takes.
constexpr std::size_t PixelRowBytes(std::uint32_t columns, std::uint32_t levels) noexcept {
  return ((static_cast<std::size_t>(columns) * BitsPerPixel(levels)) + 7) / 8;
}

// A picture to be shown, given a strip at a time, as its owner makes it.
//
// Each pixel is its level, from 0 for black to Levels() - 1 for white,
// packed from the top bits of each byte down: at two levels, a set bit is
// white. A row starts on a byte of its own, and a strip's rows follow one
// another. The strips together cover the panel, each pixel once, and each
// begins and spans a multiple of the panel's Display::ColumnStep() columns,
// but where it reaches the panel's right edge. They may be rows of the
// panel, columns of it, or anything else that does: a page drawn the way it
// is read, on a panel turned a quarter, is drawn a few of its rows at a
// time, which are columns of the panel.
//
// The panel asks for them from the first to the last, in that order, once
// in each pass it makes, and a strip has to be the same each time it is
// asked for.
//
// A picture made as it is read or drawn, over many turns of the loop, has
// its strips ready one at a time (StripReady()): the panel waits for each.
// Its owner, once it has made one, can give the panel a turn
// (Display::Tick()) for it to be taken at once, and then make the next in
// the same memory.
class PanelPicture {
 public:
  // How many levels its pixels have: 2, 4 or 16.
  virtual std::uint32_t Levels() const noexcept = 0;
  // How many strips it is given in, and where strip `index` lies.
  virtual std::size_t StripCount() const noexcept = 0;
  virtual PanelRect StripRect(std::size_t index) const noexcept = 0;
  // Whether strip `index` can be had now. The panel asks before it asks for
  // each strip, and while the answer is no it waits, asking again at each
  // Tick(). Yes, unless the picture says otherwise.
  virtual bool StripReady(std::size_t index) const noexcept {
    static_cast<void>(index);
    return true;
  }
  // The pixels of strip `index`: StripRect(index).rows rows of
  // PixelRowBytes(StripRect(index).columns, Levels()) bytes each. The panel
  // is done with them before it next asks the picture anything. Empty if
  // the strip could not be made, and then the panel gives the picture up.
  virtual std::span<const std::uint8_t> Strip(std::size_t index) noexcept = 0;

  // Told at the moment the refresh that shows it is started, and when the
  // picture is on the panel, for whoever times them. Neither need do
  // anything.
  virtual void RefreshStarted() noexcept {}
  virtual void OnThePanel() noexcept {}

 protected:
  ~PanelPicture() = default;  // Never destroyed through the interface.
};

// What the panel came to in showing a picture: the refresh it was shown by,
// whether its grays were, and how long each part took, on the clock the
// panel was given. A part that was not made is 0.
struct ShowReport {
  // The refresh it was shown by. A fast refresh the panel could not have
  // made right, because it does not know what it shows, is made a half
  // one.
  RefreshMode mode = RefreshMode::kFull;
  // It had grays and they were shown; and if it had and they were not,
  // because the showing was hurried (Display::Hurry()).
  bool grays = false;
  bool graysLeftOut = false;
  // It was given up: its refresh not yet started when it was abandoned
  // (Display::Abandon()), or a strip could not be made.
  bool givenUp = false;
  // The panel took the picture again after showing it, to be ready for a
  // fast refresh after it.
  bool settled = false;
  std::uint64_t writeUs = 0;      // The strips for the refresh, given and sent.
  std::uint64_t refreshUs = 0;    // The refresh.
  std::uint64_t grayWriteUs = 0;  // The strips again, for the grays.
  std::uint64_t grayPassUs = 0;   // The refresh that showed the grays.
  std::uint64_t settleUs = 0;     // The strips again, after it was shown.
  std::uint64_t refreshAtUs = 0;  // When the refresh was started.
  std::uint64_t shownAtUs = 0;    // When the picture was on the panel, its grays apart.
};

// One panel. Implemented by each hardware port. Not for use from two tasks
// at once.
class Display {
 public:
  virtual DisplaySize Size() const noexcept = 0;

  // How the panel is turned in the device, to be read: what a page drawn
  // the way it is read has to be turned back by to go into the panel's
  // strips. Nothing, for a panel read as it stands.
  virtual PanelTurn ReadingTurn() const noexcept { return PanelTurn::kNone; }

  // How many levels of gray the panel shows, black and white among them,
  // evenly spaced: 2, 4 or 16. A picture in more levels than these is shown
  // in these, each pixel the nearest.
  virtual std::uint32_t Levels() const noexcept { return 2; }

  // The columns a strip of a picture may begin at and span: a multiple of
  // this, but at the panel's right edge (PanelPicture). 8 where the
  // panel's controller keeps a pixel a bit, eight to a byte.
  virtual std::uint16_t ColumnStep() const noexcept { return 1; }

  // Wakes the panel and prepares it. Call before anything else, and again
  // after Sleep(). Whatever it showed stays on it, but the next picture is
  // shown by a full or half refresh (a fast one is made a half one). May
  // take some tens of milliseconds. Returns false if the panel could not be
  // set up.
  [[nodiscard]] virtual bool Start() noexcept = 0;

  // Begins showing `picture` by a refresh of `mode`, and returns at once;
  // the work is done in Tick(). The picture is asked for its strips as the
  // panel needs them, and has to stay as it is until Holding() is false or
  // another picture is shown. `restAfterUs` is how long to keep the drive
  // voltages up after the picture is shown, for another to follow sooner; 0
  // switches them off at once. Returns false, taking nothing, if the panel
  // is not started or is busy (Busy()), or the picture has more levels than
  // 16 or none of the panel's step.
  [[nodiscard]] virtual bool Show(PanelPicture& picture, RefreshMode mode, std::uint64_t restAfterUs) noexcept = 0;

  // Writes `picture` into the panel ahead of time, where the panel can keep
  // it without showing it, so that Show() of it by a fast refresh, if
  // nothing else is shown or prepared first, starts the refresh at once.
  // The picture is the same object, as it was when prepared. Taken, and the
  // work done in Tick(), only when the panel is not busy and could make a
  // fast refresh right; a panel that cannot keep a picture so takes
  // nothing. Returns whether it was taken. The picture is not held: it is
  // asked for its strips now, and again only if it is shown.
  [[nodiscard]] virtual bool Prepare(PanelPicture& picture) noexcept {
    static_cast<void>(picture);
    return false;
  }

  // Does what showing a picture needs: asks for strips and writes them,
  // starts refreshes, and looks whether the panel has finished one, until
  // the panel's clock reaches `untilUs` or there is nothing to do but wait.
  // Call often.
  virtual void Tick(std::uint64_t untilUs) noexcept = 0;

  // True while the panel will take no picture (Show()): writing one for its
  // refresh, refreshing, writing its grays or writing it again after it.
  // While the drive voltages are only kept up after a picture, it is not
  // busy, and the next picture is shown at once.
  virtual bool Busy() const noexcept = 0;

  // Whether Tick() has work it can do now, without waiting for the panel's
  // controller, the clock or a strip that is not ready: strips to write.
  virtual bool WorkWaiting() const noexcept = 0;

  // True while the picture last shown, or being shown, may still be asked
  // for its strips. Until then whoever drew it keeps it as it is.
  virtual bool Holding() const noexcept = 0;

  // Lets go of the picture being shown: nothing more is asked of it or told
  // it, and its owner may do as it likes with it. If
  // its refresh has not started, it is not shown (ShowReport::givenUp). If
  // it has, a refresh under way is let finish, with the drive voltages
  // switched off at its end, but what would have followed is not done: its
  // grays, and its being written again for a fast refresh to follow. True
  // if there was a picture held. The panel may still be busy, finishing the
  // refresh or switching off. The next picture is shown by a full or half
  // refresh where a fast one would not be right. A picture being written
  // ahead (Prepare()) is written no further, and the panel takes the next
  // at once; it is written again in full if it is shown. True if there was
  // a picture held or one being written ahead.
  virtual bool Abandon() noexcept = 0;

  // The picture being shown is wanted to be done with soon: its grays, if
  // they have not begun to be written, are left out, and the drive
  // voltages are switched off as soon as it is on the panel.
  virtual void Hurry() noexcept = 0;

  // True if the panel refused something or never finished it. Nothing more
  // is shown.
  virtual bool Failed() const noexcept = 0;

  // What showing the last picture came to, so far.
  virtual const ShowReport& LastShow() const noexcept = 0;

  // Puts the panel into its lowest-power state, the picture left on it, and
  // returns true. If the drive voltages are still up, it switches them off
  // first and returns false: call it again once the panel is not busy.
  // Nothing more is asked of the picture last shown; after Start() the next
  // is shown by a full or half refresh. Returns false, too, if the panel is
  // busy (Busy()) or has failed.
  [[nodiscard]] virtual bool Sleep() noexcept = 0;

 protected:
  ~Display() = default;  // Never destroyed through the interface.
};

}  // namespace bn::core
