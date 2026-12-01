#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "core/display.h"

// The e-ink panel, as the rest of the firmware sees it.
//
// The panel's controller holds two full images in its own memory, called
// planes here. There is no copy of the screen anywhere else: pictures are
// produced a band of rows at a time and written straight into a plane, and a
// refresh then moves the panel from one image to the other.
//
// Pixels are in the panel's own orientation, which need not be the way the
// device is held: turning a page into panel rows is the drawing code's job.
//
// The two planes are roles, "new image" and "old image". What a refresh
// leaves in them, and what switching the drive voltages off does to them,
// is the controller's own: a port says which of the two ways below its
// panel keeps them (PlaneController::PlanesKept()). Each was found on a device.
//
// Swapping, as the X4's controller does (found by reading its planes back):
//
//  - A fast refresh swaps the roles. The plane that held the new image is
//    now the old-image plane, and holds what the panel shows. The new-image
//    plane holds the image before that, ready to be written over.
//  - A full or half refresh swaps nothing.
//  - Switching the drive voltages off puts the roles back as they were
//    when the voltages came on. After an odd number of fast refreshes that
//    undoes the last swap: the old-image plane is then one image behind the
//    panel, and anything written to the new-image plane for later is in the
//    wrong one.
//  - That holds for fast refreshes alone. With a full or half refresh among
//    them, or a gray pass after one, the X4's planes were read back after
//    the switch-off where it does not put them, and what the controller
//    does then is not known: after a switch-off, what either plane holds
//    is not to be counted on.
//
// Copying, as the X3's controller does (found by what its refreshes drew):
//
//  - Every refresh copies the new image into the old-image plane: both
//    then hold what the panel shows.
//  - Switching the voltages off changes neither.
//
// On either, nothing can be written while the panel is busy.
//
// So, for whatever drives the panel:
//
//  - With the voltages on, the old-image plane needs nothing after a fast
//    refresh. Write the next image and refresh again. (Swapping, the
//    new-image plane then holds the image before the one shown; copying,
//    the one shown.)
//  - On a panel that swaps, after the voltages have been switched off,
//    write the old-image plane with what the panel shows before the next
//    fast refresh, and write again anything written ahead of time. On one
//    that copies, there is nothing to do.
//  - A full or half refresh ignores the old-image plane. Writing both
//    planes before one leaves everything right on either.

namespace bn::hw {

// Which of the controller's two images: see above for what a refresh leaves
// in each.
enum class DisplayPlane : std::uint8_t {
  kNew = 0,  // What the next refresh will show.
  kOld = 1,  // What the panel shows now. A fast refresh compares against it.
};

// How a panel's controller keeps its two planes through refreshes and
// switch-offs: the two ways at the top of this file.
enum class PlaneKeeping : std::uint8_t {
  kSwapping = 0,  // A fast refresh swaps them; after switching off, not known.
  kCopying = 1,   // Every refresh copies the new image into the old.
};

// What the panel does once a refresh is finished.
enum class AfterRefresh : std::uint8_t {
  kStayPowered = 0,  // Keep its drive voltages up: the next refresh starts sooner.
  // Switch them off. The image stays; nothing more is drawn from the
  // battery. On a panel that swaps its planes, they go back to the roles
  // they had before the voltages came on.
  kPowerOff = 1,
};

// A rectangle of a plane, in whole bytes across: `rows` rows from
// `firstRow`, and in each of them `bytes` bytes from byte `firstByte` (the
// pixels from 8 * firstByte).
struct DisplayWindow {
  std::uint16_t firstRow = 0;
  std::uint16_t rows = 0;
  std::uint16_t firstByte = 0;
  std::uint16_t bytes = 0;

  // The bytes it holds.
  constexpr std::size_t Size() const noexcept { return static_cast<std::size_t>(rows) * bytes; }

  // Whether it is something, lies inside a panel of `size`, and `dataSize`
  // bytes fill it exactly.
  constexpr bool Fits(core::DisplaySize size, std::size_t dataSize) const noexcept {
    return rows > 0 && bytes > 0 && std::size_t{firstRow} + rows <= size.height &&
           std::size_t{firstByte} + bytes <= size.RowBytes() && dataSize == Size();
  }
};

// One panel. Implemented by each hardware port. Not for use from two tasks
// at once.
class PlaneController {
 public:
  virtual core::DisplaySize Size() const noexcept = 0;

  // How the panel is turned in the device, to be read: what a page drawn
  // the way it is read has to be turned back by to go into the panel's
  // rows. Nothing, for a panel read as it stands.
  virtual core::PanelTurn ReadingTurn() const noexcept { return core::PanelTurn::kNone; }

  // How many levels of gray the panel shows, black and white among them,
  // evenly spaced: 2 on a panel driven black and white, 4 on one with a
  // gray pass (StartGrayRefresh()), which shows two grays between them.
  virtual std::uint32_t Levels() const noexcept { return 2; }

  // How the controller keeps its two planes through refreshes and
  // switch-offs: see the top of this file for what each way asks of
  // whatever drives the panel. Every port says, there being no way that
  // every panel has.
  virtual PlaneKeeping PlanesKept() const noexcept = 0;

  // Wakes the panel and prepares it; both planes end up white. Call before
  // anything else, and again after Sleep(). A refresh still in progress is
  // abandoned: one may have been left running by the program's last run.
  // May take some tens of milliseconds. Returns false if the panel could
  // not be set up.
  [[nodiscard]] virtual bool Start() noexcept = 0;

  // Writes whole rows into a plane, starting at row `firstRow`. `rows` holds
  // one or more rows of Size().RowBytes() bytes each: the first byte is the
  // leftmost eight pixels, its top bit the leftmost of those, and a set bit
  // is white. Returns false, writing nothing, if the panel is not started
  // or is busy, or the rows do not fit.
  [[nodiscard]] virtual bool WriteRows(DisplayPlane plane, std::uint16_t firstRow,
                                       std::span<const std::uint8_t> rows) noexcept = 0;

  // Writes a window of a plane, leaving the rest as it was. `data` is its
  // rows in order, each window.bytes bytes, packed as WriteRows() takes
  // them. A window one byte wide and the panel's height is eight columns of
  // pixels: how a picture is written into a panel turned a quarter, eight of
  // its rows at a time. Returns false, writing nothing, if the panel is not
  // started or is busy, or the window does not fit (DisplayWindow::Fits()).
  [[nodiscard]] virtual bool WriteWindow(DisplayPlane plane, DisplayWindow window,
                                         std::span<const std::uint8_t> data) noexcept = 0;

  // Copies whole rows out of a plane, in the form WriteRows() takes them:
  // what the panel itself holds. This is for checking that the planes are
  // what the code driving the panel believes them to be. It is slow, and no
  // part of showing a picture. Returns false if the panel is busy, or
  // cannot be read at all.
  [[nodiscard]] virtual bool ReadRows(DisplayPlane plane, std::uint16_t firstRow,
                                      std::span<std::uint8_t> rows) noexcept = 0;

  // Starts a refresh and returns at once; Busy() says when it is over.
  // Returns false, starting nothing, if the panel is not started or is busy.
  [[nodiscard]] virtual bool StartRefresh(core::RefreshMode mode, AfterRefresh after) noexcept = 0;

  // Starts the gray pass, on a panel that shows grays, and returns at once;
  // Busy() says when it is over. It follows a full or half refresh that
  // showed a picture with each of its grays black. The planes then mark
  // which pixels are gray, a set bit marking one: the old-image plane every
  // gray pixel, the new-image plane the dark grays among them. A pixel the
  // old plane marks is moved from black towards white: to a dark gray where
  // the new plane marks it too, to a light gray where it does not. A pixel
  // the old plane does not mark is left as it is. The planes say nothing of
  // the picture afterwards; the next full or half refresh shows black and
  // white again, from what is written for it. Returns false, starting
  // nothing, on a panel that shows no grays, or if it is not started or is
  // busy.
  [[nodiscard]] virtual bool StartGrayRefresh(AfterRefresh after) noexcept {
    static_cast<void>(after);
    return false;
  }

  // True while the panel is working on something and will take nothing new.
  virtual bool Busy() noexcept = 0;

  // Switches the panel's drive voltages off, if a refresh left them on, and
  // returns at once; Busy() says when it is done. The image stays, and the
  // planes keep what they hold. On a panel that swaps them, they go back to
  // the roles they had before the voltages came on, so the old-image plane
  // may need writing again (see the top of this file). Returns false if the
  // panel is not started or is busy.
  [[nodiscard]] virtual bool PowerOff() noexcept = 0;

  // Puts the panel into its lowest-power state. The image stays on it, but
  // the planes are not kept: Start() begins again with both white. If the
  // drive voltages are still on, this switches them off first and waits,
  // which takes a fraction of a second. Returns false if the panel is busy.
  [[nodiscard]] virtual bool Sleep() noexcept = 0;

 protected:
  ~PlaneController() = default;  // Never destroyed through the interface.
};

}  // namespace bn::hw
