#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

// The e-ink panel, as the rest of the firmware sees it: something that
// shows pictures.
//
// The drawing code does not hand over a picture whole. It supplies one strip
// at a time, when the panel asks (PanelPicture), and keeps only the data it
// draws from. The firmware's memory holds no copy of the screen unless a
// panel's own port keeps one. The port decides how a picture gets onto the
// glass. A panel whose controller holds two planes of one bit per pixel
// (hw/plane_controller.h, through hw/plane_panel.h) asks for the strips
// once for black and white and again for the grays. Where its controller
// needs the picture again before the next fast refresh, it asks once more,
// after the picture is shown. A panel whose picture the firmware keeps in a
// frame in its own memory would ask once. The drawing code knows none of
// this: it states the kind of refresh it wants, supplies the strips when
// asked, and keeps the picture unchanged until the panel reports that it
// has finished with it (Display::Holding()).
//
// Pixels are in the panel's own orientation, which may differ from the way
// the device is held. Turning a page into the panel's strips is the drawing
// code's job (Display::ReadingTurn()).

namespace bn::core {

// How the panel gets from the picture it shows to the next.
enum class RefreshMode : std::uint8_t {
  // Drives every pixel through black and white to its new value. The
  // slowest mode, and it flashes, but it leaves no trace of earlier pictures.
  kFull = 0,
  // A shortened form of the full refresh: quicker, still flashes, and
  // leaves almost no trace of earlier pictures.
  kHalf = 1,
  // Drives only the pixels that change. Quick and without a flash, but each
  // fast refresh leaves a little ghosting behind, which a half or full
  // refresh clears.
  kFast = 2,
};

// How to rotate the panel's picture from the panel's own orientation so
// that it stands the way a book is read on the device.
enum class PanelTurn : std::uint8_t {
  kNone = 0,
  kClockwise = 1,      // A quarter-turn clockwise.
  kHalf = 2,           // Upside down.
  kAnticlockwise = 3,  // A quarter-turn counterclockwise.
};

// Whether `turn` is a quarter-turn, either way, which swaps the picture's width
// and height.
constexpr bool IsQuarterTurn(PanelTurn turn) noexcept {
  return turn == PanelTurn::kClockwise || turn == PanelTurn::kAnticlockwise;
}

struct DisplaySize {
  std::uint16_t width = 0;   // Pixels in a row.
  std::uint16_t height = 0;  // Rows.
  // Radius in pixels of each corner of the visible area. The panel still
  // accepts the full rectangle. Layouts can opt to keep text clear of the corners.
  std::uint16_t cornerRadius = 0;

  // Bytes one row occupies at one bit per pixel.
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

// The bits that one pixel of a picture with `levels` levels occupies: 1 for
// 2 levels, 2 for 4, and 4 for 16. Returns 0 for any other number, which no
// picture has.
constexpr std::uint32_t BitsPerPixel(std::uint32_t levels) noexcept {
  return levels == 2 ? 1 : levels == 4 ? 2 : levels == 16 ? 4 : 0;
}

// The bytes that a row of `columns` pixels of a picture with `levels`
// levels occupies.
constexpr std::size_t PixelRowBytes(std::uint32_t columns, std::uint32_t levels) noexcept {
  return ((static_cast<std::size_t>(columns) * BitsPerPixel(levels)) + 7) / 8;
}

// A picture to be shown, which its owner supplies one strip at a time as it
// produces them.
//
// Each pixel holds its level, from 0 for black to Levels() - 1 for white,
// packed from the top bits of each byte down: at two levels, a set bit is
// white. Each row starts on a new byte, and a strip's rows follow one
// another. Together the strips cover the panel, each pixel exactly once.
// Each strip begins at and spans a multiple of the panel's
// Display::ColumnStep() columns, except where it reaches the panel's right
// edge. The strips may be rows of the panel, columns of it, or any other
// shape that meets these rules. For example, a page drawn in reading
// orientation on a panel turned a quarter is drawn a few of its rows at a
// time, and those rows are columns of the panel.
//
// The panel asks for the strips in order from first to last, once in each
// pass it makes, and a strip must be the same each time the panel asks for
// it.
//
// A picture that its owner produces as it reads or draws it, over many turns
// of the loop, has its strips ready one at a time (StripReady()), and the
// panel waits for each. After producing a strip, the owner can give the
// panel a turn (Display::Tick()) so that the panel reads the strip at once,
// and then produce the next strip in the same memory.
class PanelPicture {
 public:
  // How many levels its pixels have: 2, 4 or 16.
  virtual std::uint32_t Levels() const noexcept = 0;
  // The number of strips the picture is supplied in, and where strip
  // `index` lies.
  virtual std::size_t StripCount() const noexcept = 0;
  virtual PanelRect StripRect(std::size_t index) const noexcept = 0;
  // Whether strip `index` is available now. The panel calls this before it
  // asks for each strip, and while the answer is false it waits, calling
  // again at each Tick(). Returns true unless the picture overrides it.
  virtual bool StripReady(std::size_t index) const noexcept {
    static_cast<void>(index);
    return true;
  }
  // The pixels of strip `index`: StripRect(index).rows rows of
  // PixelRowBytes(StripRect(index).columns, Levels()) bytes each. The panel
  // has finished with them before it next calls the picture. Returns an
  // empty span if the strip could not be produced, and the panel then gives
  // up the picture.
  virtual std::span<const std::uint8_t> Strip(std::size_t index) noexcept = 0;

  // The panel calls these at the moment the refresh that shows the picture
  // starts, and when the picture is on the panel, for any code that times
  // them. Neither needs to do anything.
  virtual void RefreshStarted() noexcept {}
  virtual void OnThePanel() noexcept {}

 protected:
  ~PanelPicture() = default;  // Never destroyed through the interface.
};

// The result of showing a picture: the refresh that showed it, whether its
// grays were shown, and how long each part took, on the clock the panel was
// given. A part that did not happen is 0.
struct ShowReport {
  // The refresh that showed it. Where the panel could not have made a fast
  // refresh correctly, because it does not know what it shows, it makes a
  // half refresh instead.
  RefreshMode mode = RefreshMode::kFull;
  // Whether the picture had grays and they were shown; and whether it had
  // grays that were not shown, because the showing was hurried
  // (Display::Hurry()).
  bool grays = false;
  bool graysLeftOut = false;
  // The picture was given up: its refresh had not yet started when it was
  // abandoned (Display::Abandon()), or a strip could not be produced.
  bool givenUp = false;
  // The panel read the picture's strips again after showing it, to be ready
  // for a following fast refresh.
  bool settled = false;
  std::uint64_t writeUs = 0;      // Supplying and sending the strips for the refresh.
  std::uint64_t refreshUs = 0;    // The refresh.
  std::uint64_t grayWriteUs = 0;  // The strips again, for the grays.
  std::uint64_t grayPassUs = 0;   // The refresh that showed the grays.
  std::uint64_t settleUs = 0;     // The strips again, after it was shown.
  std::uint64_t refreshAtUs = 0;  // When the refresh started.
  std::uint64_t shownAtUs = 0;    // When the picture was on the panel, apart from its grays.
};

// One panel. Each hardware port implements it. Not for use from two tasks
// at once.
class Display {
 public:
  virtual DisplaySize Size() const noexcept = 0;

  // How the panel is turned in the device for reading: the turn that a page
  // drawn in reading orientation must be turned back by to go into the
  // panel's strips. kNone for a panel that is read as it stands.
  virtual PanelTurn ReadingTurn() const noexcept { return PanelTurn::kNone; }

  // How many evenly spaced levels of gray the panel shows, including black
  // and white: 2, 4 or 16. The panel shows a picture with more levels in
  // its own levels, with each pixel at the nearest one.
  virtual std::uint32_t Levels() const noexcept { return 2; }

  // The columns at which a strip of a picture may begin, and that it may
  // span: a multiple of this, except at the panel's right edge
  // (PanelPicture). 8 where the panel's controller stores one bit per
  // pixel, eight pixels to a byte.
  virtual std::uint16_t ColumnStep() const noexcept { return 1; }

  // Wakes the panel and prepares it. Call it before anything else, and
  // again after Sleep(). Whatever the panel showed stays on it, but it shows
  // the next picture by a full or half refresh (a fast refresh becomes a
  // half one). May take some tens of milliseconds. Returns false if the
  // panel could not be set up.
  [[nodiscard]] virtual bool Start() noexcept = 0;

  // Begins showing `picture` by a refresh of `mode`, and returns at once;
  // Tick() does the work. The panel asks the picture for its strips as it
  // needs them, and the picture must stay unchanged until Holding() is
  // false or another picture is shown. `restAfterUs` is how long to keep
  // the drive voltages up after the picture is shown, so that another can
  // follow sooner; 0 switches them off at once. Returns false, and does not
  // accept the picture, if the panel is not started or is busy (Busy()), or
  // the picture's Levels() is not 2, 4 or 16. The one picture that a busy
  // panel accepts is the one it is writing ahead (Prepare()). The panel then
  // continues that writing from the strip it had reached, where the refresh
  // needs no more than what the panel writes ahead, and otherwise writes the
  // picture again in full.
  [[nodiscard]] virtual bool Show(PanelPicture& picture, RefreshMode mode, std::uint64_t restAfterUs) noexcept = 0;

  // Writes `picture` into the panel ahead of time, where the panel can keep
  // it without showing it. A later Show() of it then starts the refresh at
  // once, if the refresh needs no more than what the panel wrote ahead, if
  // nothing else is shown or prepared first, and if the picture is the same
  // object, unchanged since it was prepared. A Show() of it while the panel is
  // still writing it continues the writing (Show()). The panel accepts the
  // picture, and Tick() does the work, only when the panel is not busy and
  // could make a fast refresh correctly; a panel that cannot keep a picture
  // this way accepts none. Returns whether the panel accepted the picture. The
  // panel does not hold the picture: it asks for the strips now, and again
  // only if the picture is shown.
  [[nodiscard]] virtual bool Prepare(PanelPicture& picture) noexcept {
    static_cast<void>(picture);
    return false;
  }

  // Does the work that showing a picture needs: asks for strips and writes
  // them, starts refreshes, and checks whether the panel has finished one,
  // until the panel's clock reaches `untilUs` or nothing is left to do but
  // wait. Call it often.
  virtual void Tick(std::uint64_t untilUs) noexcept = 0;

  // True while the panel will not accept a picture (Show()): while it writes
  // a picture for its refresh, refreshes, writes the grays, or writes the
  // picture again afterwards. While the panel only keeps the drive voltages
  // up after a picture, it is not busy, and it shows the next picture at
  // once.
  virtual bool Busy() const noexcept = 0;

  // Whether Tick() has work it can do now, without waiting for the panel's
  // controller, the clock or a strip that is not ready: strips to write.
  virtual bool WorkWaiting() const noexcept = 0;

  // True while the panel may still ask the picture last shown, or being
  // shown, for its strips. Until then its owner keeps it unchanged.
  virtual bool Holding() const noexcept = 0;

  // Releases the picture being shown: the panel makes no further calls to
  // it, and its owner may do anything with it. If its refresh has not
  // started, the panel does not show it (ShowReport::givenUp). If the
  // refresh has started, the panel lets it finish and switches the drive
  // voltages off at its end, but skips what would have followed: the grays,
  // and writing the picture again for a following fast refresh. The panel
  // may still be busy, finishing the refresh or switching off. The panel shows
  // the next picture by a full or half refresh where a fast one would not
  // be correct. If a picture is being written ahead (Prepare()), the panel
  // stops writing it and accepts the next picture at once; if the prepared
  // picture is shown later, the panel writes it again in full. True if
  // there was a picture held or one being written ahead.
  virtual bool Abandon() noexcept = 0;

  // Asks the panel to finish with the picture being shown soon: it leaves
  // out the grays if it has not begun to write them, and it switches the
  // drive voltages off as soon as the picture is on the panel.
  virtual void Hurry() noexcept = 0;

  // Another page turn is already queued. A panel may release the picture
  // and briefly keep the drive voltages up for the next Show(). Keep calling
  // Tick() during that wait, even while laying out the next page.
  virtual void HurryForTurn() noexcept { Hurry(); }
  virtual bool WaitingForTurn() const noexcept { return false; }

  // True if the panel rejected an operation or never finished one. The panel
  // shows nothing more until it is started again (Start()).
  virtual bool Failed() const noexcept = 0;

  // The result of showing the last picture, so far.
  virtual const ShowReport& LastShow() const noexcept = 0;

  // Puts the panel into its lowest-power state, leaving the picture on it,
  // and returns true. If the drive voltages are still up, it switches them
  // off first and returns false: call it again once the panel is not busy.
  // The panel asks nothing more of the picture last shown; after Start(),
  // it shows the next picture by a full or half refresh. Also returns false
  // if the panel is busy (Busy()) or has failed.
  [[nodiscard]] virtual bool Sleep() noexcept = 0;

 protected:
  ~Display() = default;  // Never destroyed through the interface.
};

}  // namespace bn::core
