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
// Pixels are in the panel's own orientation, which may differ from the way
// the device is held. Turning a page into panel rows is the drawing code's
// job.
//
// The two planes are roles, "new image" and "old image". What a refresh
// leaves in them, and what switching the drive voltages off does to them,
// depends on the controller. A port reports which of the two ways below its
// panel keeps them in (PlaneController::PlanesKept()). Each way was found on
// a device.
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
//  - That holds only for fast refreshes. With a full or half refresh among
//    them, or a gray pass after one, reading the X4's planes back after the
//    switch-off found them where that rule does not put them, and what the
//    controller does then is not known. So after a switch-off, the code
//    that drives the panel must not rely on what either plane holds.
//
// Copying, as the X3's controller does (found by what its refreshes drew):
//
//  - Every refresh copies the new image into the old-image plane: both
//    then hold what the panel shows.
//  - Switching the voltages off changes neither.
//
// On either, nothing can be written while the panel is busy.
//
// So, for the code that drives the panel:
//
//  - With the voltages on, the old-image plane needs nothing after a fast
//    refresh. Write the next image and refresh again. (On a panel that
//    swaps, the new-image plane then holds the image before the one shown;
//    on one that copies, it holds the one shown.)
//  - On a panel that swaps, after the voltages have been switched off,
//    write the old-image plane with what the panel shows before the next
//    fast refresh, and write again anything written ahead of time. On one
//    that copies, there is nothing to do.
//  - A full or half refresh ignores the old-image plane: write the new-image
//    plane alone before one. On a panel that copies, the refresh then leaves
//    both planes correct. On one that swaps, it leaves the old-image plane as
//    it was, so write both planes first if a fast refresh is to follow before
//    the voltages are switched off.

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
  // Switch them off. The image stays, and the panel draws nothing more from
  // the battery. On a panel that swaps its planes, they go back to the roles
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

  // Whether it is not empty, lies inside a panel of `size`, and is filled
  // exactly by `dataSize` bytes.
  constexpr bool Fits(core::DisplaySize size, std::size_t dataSize) const noexcept {
    return rows > 0 && bytes > 0 && std::size_t{firstRow} + rows <= size.height &&
           std::size_t{firstByte} + bytes <= size.RowBytes() && dataSize == Size();
  }
};

// One panel. Each hardware port implements it. Not for use from two tasks
// at once.
// The longest that a controller works on one thing, which is a refresh. A
// driver stops waiting for the end of a refresh that has taken longer, and
// the code that drives the panel treats the refresh as failed
// (PlanePanel::kGiveUpUs).
inline constexpr std::uint64_t kLongestBusyUs = 30'000'000;

class PlaneController {
 public:
  virtual core::DisplaySize Size() const noexcept = 0;

  // How the panel is turned in the device for reading: the turn that a page
  // drawn in reading orientation must be turned back by to go into the
  // panel's rows. kNone for a panel that is read as it stands.
  virtual core::PanelTurn ReadingTurn() const noexcept { return core::PanelTurn::kNone; }

  // How many evenly spaced levels of gray the panel shows, including black
  // and white: 2 on a panel driven in black and white, and 4 on one with a
  // gray pass (StartGrayRefresh()), which shows two grays between them.
  virtual std::uint32_t Levels() const noexcept { return 2; }

  // How the controller keeps its two planes through refreshes and
  // switch-offs: see the top of this file for what each way requires of the
  // code that drives the panel. Every port must report it, because no single
  // way holds for every panel.
  virtual PlaneKeeping PlanesKept() const noexcept = 0;

  // Wakes the panel and prepares it; both planes end up white. Call before
  // anything else, and again after Sleep(). Start() abandons a refresh still
  // in progress, which the program's last run may have left running. May
  // take some tens of milliseconds. Returns false if the panel could not be
  // set up.
  [[nodiscard]] virtual bool Start() noexcept = 0;

  // Writes whole rows into a plane, starting at row `firstRow`. `rows` holds
  // one or more rows of Size().RowBytes() bytes each: the first byte is the
  // leftmost eight pixels, its top bit the leftmost of those, and a set bit
  // is white. Returns false, writing nothing, if the panel is not started
  // or is busy, or the rows do not fit.
  [[nodiscard]] virtual bool WriteRows(DisplayPlane plane, std::uint16_t firstRow,
                                       std::span<const std::uint8_t> rows) noexcept = 0;

  // Writes a window of a plane, leaving the rest as it was. `data` is its
  // rows in order, each window.bytes bytes, packed as WriteRows() accepts
  // them. A window one byte wide and the panel's height is eight columns of
  // pixels. This is how a picture is written into a panel turned a quarter,
  // eight of the picture's rows at a time. Returns false, writing nothing, if
  // the panel is not started or is busy, or the window does not fit
  // (DisplayWindow::Fits()).
  [[nodiscard]] virtual bool WriteWindow(DisplayPlane plane, DisplayWindow window,
                                         std::span<const std::uint8_t> data) noexcept = 0;

  // Copies whole rows out of a plane, in the form WriteRows() accepts them:
  // what the panel itself holds. This is for checking that the planes are
  // what the code driving the panel believes them to be. It is slow, and not
  // part of showing a picture. Returns false if the panel is busy, or cannot
  // be read at all.
  [[nodiscard]] virtual bool ReadRows(DisplayPlane plane, std::uint16_t firstRow,
                                      std::span<std::uint8_t> rows) noexcept = 0;

  // Starts a refresh and returns at once; Busy() reports when it is over. A
  // full or half refresh shows the new image whatever the old-image plane
  // holds. Returns false, starting nothing, if the panel is not started or is
  // busy, or if the driver finds that the controller did not begin the
  // refresh. Where Power has just switched the device on, the first refresh may
  // wait until the button has been down for long enough, and if it came up too
  // soon the device switches off instead (hw/power_on_hold.h).
  [[nodiscard]] virtual bool StartRefresh(core::RefreshMode mode, AfterRefresh after) noexcept = 0;

  // Starts the gray pass, on a panel that shows grays, and returns at once;
  // Busy() reports when it is over. The pass follows a full or half refresh
  // that showed a picture with each of its grays as black. The planes then
  // mark which pixels are gray, with a set bit for each: the old-image plane
  // marks every gray pixel, and the new-image plane marks the dark grays
  // among them. The pass moves a pixel that the old plane marks from black
  // toward white: to a dark gray where the new plane marks it too, and to a
  // light gray where it does not. It leaves a pixel that the old plane does
  // not mark as it is. Afterwards the planes do not hold the picture; the
  // next full or half refresh shows black and white again, from what is
  // written for it. Returns false, and starts nothing, on a panel that shows
  // no grays, or in the cases where StartRefresh() does.
  [[nodiscard]] virtual bool StartGrayRefresh(AfterRefresh after) noexcept {
    static_cast<void>(after);
    return false;
  }

  // True while the panel is working on something and will accept nothing new.
  virtual bool Busy() noexcept = 0;

  // When Busy() returns false, check whether the driver failed to send a
  // later command of the operation. A failure lasts until the next Start().
  virtual bool Failed() const noexcept { return false; }

  // Switches the panel's drive voltages off, if a refresh left them on, and
  // returns at once; Busy() reports when it is done. The image stays, and
  // the planes keep what they hold. On a panel that swaps them, they go back
  // to the roles they had before the voltages came on, so the old-image plane
  // may need to be written again (see the top of this file). Returns false if
  // the panel is not started or is busy, or if the driver finds that the
  // controller did not begin to switch them off.
  [[nodiscard]] virtual bool PowerOff() noexcept = 0;

  // Puts the panel into its lowest-power state. The image stays on it, but
  // the planes are not kept: Start() begins again with both white. If the
  // drive voltages are still on, this switches them off first and waits,
  // which takes a fraction of a second. Returns false if the panel is busy
  // or the controller could not enter sleep.
  [[nodiscard]] virtual bool Sleep() noexcept = 0;

  // Stops whatever the controller is doing and switches its drive voltages
  // off, by resetting it. A controller that stays busy accepts no command,
  // so only its reset line reaches it. Returns within a fifth of a second,
  // whatever state the controller is in. Afterwards the controller is not
  // started: the panel may show part of a picture, neither plane holds
  // anything known, and Start() must come before anything else. Does
  // nothing to a controller that is not started.
  virtual void Stop() noexcept = 0;

 protected:
  ~PlaneController() = default;  // Never destroyed through the interface.
};

}  // namespace bn::hw
