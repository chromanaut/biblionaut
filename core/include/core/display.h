#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

// The interface through which the rest of the firmware shows pictures on the
// e-ink panel.
//
// The drawing code supplies a picture one strip at a time, when the panel
// requests the strip (PanelPicture), so the firmware need not hold a copy of
// the screen in memory. The hardware port decides how often the panel requests
// the strips. A controller with two planes of one bit per pixel
// (hw/plane_controller.h) needs them once for black and white, and again for
// the grays. Sometimes it needs them a third time, to prepare for the next fast
// refresh. The drawing code must keep the picture unchanged until
// Display::Holding() returns false. docs/panel-and-buttons.md explains the
// refreshes and the planes.
//
// Pixels are in the panel's own orientation, which may differ from the way the
// reader holds the device. The drawing code rotates a page to match
// (Display::ReadingTurn()).

namespace bn::core {

// How the panel changes from the picture it shows to the next.
enum class RefreshMode : std::uint8_t {
  // Drives every pixel through black and white to its new value. This is the
  // slowest mode, and it flashes, but it leaves no trace of earlier pictures.
  kFull = 0,
  // A shorter full refresh. It is quicker, still flashes, and leaves almost no
  // trace of earlier pictures.
  kHalf = 1,
  // Drives only the pixels that change. It is quick and does not flash, but
  // each fast refresh leaves faint traces of earlier pictures (ghosting), which
  // a half or full refresh clears.
  kFast = 2,
};

// How to rotate the panel's picture from the panel's own orientation to the
// orientation in which the reader holds the device.
enum class PanelTurn : std::uint8_t {
  kNone = 0,
  kClockwise = 1,      // A quarter-turn clockwise.
  kHalf = 2,           // Upside down.
  kAnticlockwise = 3,  // A quarter-turn counterclockwise.
};

// Returns whether `turn` is a quarter-turn in either direction, which swaps the
// picture's width and height.
constexpr bool IsQuarterTurn(PanelTurn turn) noexcept {
  return turn == PanelTurn::kClockwise || turn == PanelTurn::kAnticlockwise;
}

struct DisplaySize {
  std::uint16_t width = 0;   // Pixels in a row.
  std::uint16_t height = 0;  // Rows.
  // The radius, in pixels, of each corner of the visible area. The panel still
  // accepts the full rectangle. A layout can keep text clear of the corners.
  std::uint16_t cornerRadius = 0;

  // Returns the size of a row in bytes at one bit per pixel.
  constexpr std::size_t RowBytes() const noexcept { return (static_cast<std::size_t>(width) + 7) / 8; }
};

// A rectangle in the panel's own pixels.
struct PanelRect {
  std::uint16_t firstRow = 0;
  std::uint16_t rows = 0;
  std::uint16_t firstColumn = 0;
  std::uint16_t columns = 0;
};

// Returns the number of bits for each pixel of a picture with `levels` levels:
// 1 for 2 levels, 2 for 4, and 4 for 16. Returns 0 for any other number, which
// no picture may have.
constexpr std::uint32_t BitsPerPixel(std::uint32_t levels) noexcept {
  return levels == 2 ? 1 : levels == 4 ? 2 : levels == 16 ? 4 : 0;
}

// Returns the size in bytes of a row of `columns` pixels at `levels` levels.
constexpr std::size_t PixelRowBytes(std::uint32_t columns, std::uint32_t levels) noexcept {
  return ((static_cast<std::size_t>(columns) * BitsPerPixel(levels)) + 7) / 8;
}

// The levels for which a plane of one bit per pixel sets a pixel's bit, for a
// picture with four levels.
enum class PlaneRule : std::uint8_t {
  kWhite,       // Level 3.
  kLight,       // Levels 2 and 3, for a panel that shows only black and white.
  kDarkGray,    // Level 1.
  kEitherGray,  // Levels 1 and 2.
};

// A strip's bits for one plane. Each row has columns / 8 bytes, with its first
// pixel in the top bit, and the rows follow one another. `bits` has exactly the
// size of the strip.
struct PlaneStrip {
  PlaneRule rule = PlaneRule::kWhite;
  std::span<std::uint8_t> bits;
};

// The result of PanelPicture::WriteBits().
enum class StripBits : std::uint8_t {
  kNotWritten,  // The picture supplies only levels.
  kNoGrays,     // The picture wrote the bits. The strip has no gray pixel.
  kGrays,       // The picture wrote the bits. The strip has a gray pixel.
};

// A picture that the panel reads one strip at a time.
//
// Each pixel holds its level, from 0 for black to Levels() - 1 for white. The
// pixels are packed into each byte from its top bits down. Each row starts on a
// new byte, and the rows of a strip follow one another.
//
// The strips may have any shape, such as rows or columns of the panel, if they
// cover each pixel of the panel exactly once. A plane stores eight pixels in a
// byte, so the first column of a strip and its width must be multiples of
// eight, as every panel's width is. The panel gives up a picture with any other
// strip (ShowReport::givenUp).
//
// The panel requests the strips in order, once in each pass. A strip must be
// the same in every pass.
//
// The picture's owner may produce the strips over many turns of the loop
// (StripReady()). It may also produce every strip in the same memory, if it
// calls Display::Tick() after each, which makes the panel read the strip.
class PanelPicture {
 public:
  // Returns the number of levels: 2, 4, or 16.
  virtual std::uint32_t Levels() const noexcept = 0;
  // Returns the number of strips, and the area of strip `index`.
  virtual std::size_t StripCount() const noexcept = 0;
  virtual PanelRect StripRect(std::size_t index) const noexcept = 0;
  // Returns whether strip `index` is available. The panel calls this before it
  // requests each strip. If it returns false, the panel waits, and calls it
  // again at each Tick().
  virtual bool StripReady(std::size_t index) const noexcept {
    static_cast<void>(index);
    return true;
  }
  // Returns the pixels of strip `index`: StripRect(index).rows rows of
  // PixelRowBytes(StripRect(index).columns, Levels()) bytes each. They must
  // stay valid until the panel's next call to the picture. Returns an empty
  // span if the owner could not produce the strip. The panel then stops showing
  // the picture (ShowReport::givenUp).
  virtual std::span<const std::uint8_t> Strip(std::size_t index) noexcept = 0;
  // Writes the bits of strip `index` for each of `planes`. A panel whose
  // controller has planes of one bit per pixel calls this before Strip(), and
  // calls Strip() only if this returns kNotWritten. Override this for a picture
  // with four levels that can make the bits in less time than the panel needs to
  // convert the levels.
  virtual StripBits WriteBits(std::size_t index, std::span<const PlaneStrip> planes) noexcept {
    static_cast<void>(index);
    static_cast<void>(planes);
    return StripBits::kNotWritten;
  }

  // The panel calls these when the refresh that shows the picture starts, and
  // when the picture is on the panel. Override them to measure times, or to
  // follow the state of the panel.
  virtual void RefreshStarted() noexcept {}
  virtual void OnThePanel() noexcept {}

 protected:
  ~PanelPicture() = default;  // Never destroyed through the interface.
};

// The result of showing a picture. The times are on the panel's clock. The time
// of a step that did not happen is 0.
struct ShowReport {
  // The mode of the refresh. If Show() requests a fast refresh but the panel
  // does not know which picture it shows, it makes a half refresh instead.
  RefreshMode mode = RefreshMode::kFull;
  // Whether the panel showed the picture's grays, and whether it omitted them,
  // because the caller hurried it or abandoned the picture (Display::Hurry(),
  // Display::Abandon()), or because the owner could not produce a strip.
  bool grays = false;
  bool graysLeftOut = false;
  // Whether the panel dropped the picture without showing it. Either the caller
  // abandoned it before its refresh started (Display::Abandon()), or the owner
  // could not produce a strip for that refresh.
  bool givenUp = false;
  // Whether the panel read the strips again after it showed the picture, to
  // prepare for a fast refresh.
  bool settled = false;
  std::uint64_t writeUs = 0;      // Reading and writing the strips for the refresh.
  std::uint64_t refreshUs = 0;    // The refresh.
  std::uint64_t grayWriteUs = 0;  // Reading and writing the strips for the grays.
  std::uint64_t grayPassUs = 0;   // The refresh that shows the grays.
  std::uint64_t settleUs = 0;     // Reading and writing the strips after the refresh.
  std::uint64_t refreshAtUs = 0;  // When the refresh started.
  std::uint64_t shownAtUs = 0;    // When the picture was on the panel, without its grays.
};

// The e-ink panel. Each hardware port implements it. Only one task may use it
// at a time.
class Display {
 public:
  virtual DisplaySize Size() const noexcept = 0;

  // Returns how to rotate the panel's picture to the orientation in which the
  // reader holds the device. The drawing code must rotate a page the opposite
  // way. Returns kNone if the two orientations are the same.
  virtual PanelTurn ReadingTurn() const noexcept { return PanelTurn::kNone; }

  // Returns the number of evenly spaced gray levels that the panel shows,
  // including black and white: 2, 4, or 16. If a picture has more levels, the
  // panel shows each pixel at its nearest level.
  virtual std::uint32_t Levels() const noexcept { return 2; }

  // Returns the size of the largest strip that the panel requests as bits
  // (PanelPicture::WriteBits()), in bytes of one plane, or 0 if it requests only
  // levels. If a picture writes the bits of its strips and none is larger, the
  // panel never requests levels.
  virtual std::size_t MostPlaneStripBytes() const noexcept { return 0; }

  // Wakes the panel and prepares it. Call this before any other function that
  // uses the panel, and again after Sleep(). The panel keeps its picture but
  // does not know which one it is, so it shows the next picture with a full or
  // half refresh. This may take some tens of milliseconds. Returns false if the
  // setup fails.
  [[nodiscard]] virtual bool Start() noexcept = 0;

  // Begins to show `picture` with a refresh of `mode`, and returns without
  // waiting. Tick() does the work. Keep the picture unchanged until Holding()
  // returns false or the panel accepts another picture. `restAfterUs` is how
  // long the panel keeps its drive voltages on after it has shown the picture,
  // so that the next refresh can start sooner. With 0, it switches them off
  // after the refresh.
  //
  // Returns false if the panel is not started or is busy (Busy()), or if the
  // picture's Levels() is not 2, 4, or 16. A busy panel still accepts the
  // picture that it is writing ahead (Prepare()).
  [[nodiscard]] virtual bool Show(PanelPicture& picture, RefreshMode mode, std::uint64_t restAfterUs) noexcept = 0;

  // Writes `picture` into the memory of the panel's controller without showing
  // it, so that a later Show() can start the refresh without delay. Tick() does
  // the work.
  //
  // Show() uses what the panel has written only if the refresh needs nothing
  // more, if the panel has accepted no other picture since, and if `picture` is
  // the same object, unchanged. Otherwise, Show() writes the picture again. If
  // the panel is still writing the picture, Show() continues from the current
  // strip.
  //
  // Returns false if the panel does not accept the picture: it is busy, it
  // could not make a correct fast refresh now, or its controller cannot keep a
  // picture this way. Holding() does not cover this picture.
  [[nodiscard]] virtual bool Prepare(PanelPicture& picture) noexcept {
    static_cast<void>(picture);
    return false;
  }

  // Reads and writes strips, starts refreshes, and checks whether a refresh has
  // ended, until the panel's clock reaches `untilUs` or the panel can only
  // wait. Call it often.
  virtual void Tick(std::uint64_t untilUs) noexcept = 0;

  // Returns whether the panel is writing, refreshing, or switching its drive
  // voltages off, or has failed, and so accepts no picture (Show()). A panel
  // that only keeps its drive voltages on after a picture is not busy.
  virtual bool Busy() const noexcept = 0;

  // Returns whether Tick() could write a strip now, without waiting for the
  // panel's controller, the clock, or a strip that is not ready.
  virtual bool WorkWaiting() const noexcept = 0;

  // Returns whether the panel may still read strips of the picture last passed
  // to Show(). The owner must not change the picture while this is true.
  virtual bool Holding() const noexcept = 0;

  // Releases the picture that the panel holds, and stops writing one ahead
  // (Prepare()). The panel makes no more calls to either, so their owner may
  // change or destroy them. Returns whether there was such a picture.
  //
  // If the refresh has not started, the panel does not show the picture
  // (ShowReport::givenUp). If it has started, the panel completes the refresh,
  // but omits the grays and does not prepare for a fast refresh. It then
  // switches its drive voltages off, so it may stay busy for a while. If a fast
  // refresh would be wrong for the next picture, the panel makes a half refresh
  // instead.
  virtual bool Abandon() noexcept = 0;

  // Makes the panel finish with the current picture soon. The panel omits the
  // grays if it has not begun their refresh, and switches the drive voltages
  // off as soon as it shows the picture.
  virtual void Hurry() noexcept = 0;

  // Like Hurry(), for use when another page turn is waiting. A panel may then
  // release the picture and keep its drive voltages on for a short time, so
  // that the next Show() starts sooner. WaitingForTurn() returns whether the
  // panel is in that short wait. Keep calling Tick() during the wait, even
  // while you lay out the next page.
  virtual void HurryForTurn() noexcept { Hurry(); }
  virtual bool WaitingForTurn() const noexcept { return false; }

  // Returns whether the panel rejected an operation or did not complete one.
  // The panel then shows nothing more until Start() succeeds.
  virtual bool Failed() const noexcept = 0;

  // Returns the result of the last Show() so far.
  virtual const ShowReport& LastShow() const noexcept = 0;

  // Puts the panel into its lowest-power state, and returns true. The picture
  // stays on the panel. If the drive voltages are on, this function only
  // switches them off and returns false. Call it again once the panel is not
  // busy. It also returns false if the panel is busy (Busy()) or has failed, or
  // if the operation fails. The panel makes no more calls to the last
  // PanelPicture. Call Start() before you show another.
  [[nodiscard]] virtual bool Sleep() noexcept = 0;

 protected:
  ~Display() = default;  // Never destroyed through the interface.
};

}  // namespace bn::core
