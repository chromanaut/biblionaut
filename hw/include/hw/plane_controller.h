#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "core/display.h"

// The interface to an e-ink panel whose controller keeps two full images in its
// own memory: the new image and the old image. They are called planes here.
// docs/panel-and-buttons.md (The panel's two planes) describes the two ways in
// which controllers keep them.
//
// PlanePanel (hw/plane_panel.h) follows these rules, and other code that drives
// the panel must do the same:
//
//  - Write nothing while the panel is busy.
//  - Before a fast refresh, make sure that the old-image plane holds what the
//    panel shows. While the voltages stay on, a fast refresh leaves that plane
//    correct for the next one.
//  - Before a full or half refresh, write only the new-image plane. Write both
//    planes only if the panel swaps its planes and a fast refresh will follow
//    before the voltages switch off.
//  - On a panel that swaps, treat both planes as unknown after the voltages
//    switch off. Before the next fast refresh, write what the panel shows into
//    the old-image plane. If a picture was written ahead, write it again.
//  - On a panel that copies, both planes hold what the panel shows after a
//    full, half, or fast refresh, so nothing has to be written again.
//
// Pixels are in the panel's own orientation (ReadingTurn()).

namespace bn::hw {

// A plane's role. A fast refresh may move the role from one of the controller's
// memories to the other (PlaneKeeping).
enum class DisplayPlane : std::uint8_t {
  kNew = 0,  // The image that the next refresh shows.
  kOld = 1,  // The image that the panel shows. A fast refresh compares the new image with it.
};

// The effect of a refresh and of a switch-off on the two planes.
enum class PlaneKeeping : std::uint8_t {
  kSwapping = 0,  // A fast refresh swaps their roles. A switch-off leaves them unknown.
  kCopying = 1,   // Every refresh copies the new image into the old. A switch-off changes neither.
};

// The drive voltages after a refresh.
enum class AfterRefresh : std::uint8_t {
  kStayPowered = 0,  // They stay on, so the next refresh starts sooner.
  // The controller switches them off. The panel keeps its picture without power.
  kPowerOff = 1,
};

// A rectangle of a plane, in whole bytes across. Its first column is pixel 8 *
// firstByte.
struct DisplayWindow {
  std::uint16_t firstRow = 0;
  std::uint16_t rows = 0;
  std::uint16_t firstByte = 0;
  std::uint16_t bytes = 0;

  constexpr std::size_t Size() const noexcept { return static_cast<std::size_t>(rows) * bytes; }

  // Returns whether the window is not empty, lies inside a panel of `size`, and
  // holds exactly `dataSize` bytes.
  constexpr bool Fits(core::DisplaySize size, std::size_t dataSize) const noexcept {
    return rows > 0 && bytes > 0 && std::size_t{firstRow} + rows <= size.height &&
           std::size_t{firstByte} + bytes <= size.RowBytes() && dataSize == Size();
  }
};

// The longest that a driver waits for the interrupt at the end of a refresh.
// After that, only the level of BUSY counts. If the controller is still busy a
// second later, PlanePanel treats the refresh as failed
// (PlanePanel::kGiveUpUs).
inline constexpr std::uint64_t kLongestBusyUs = 30'000'000;

// A panel and its controller, which each hardware port implements. One task
// uses it at a time.
class PlaneController {
 public:
  virtual core::DisplaySize Size() const noexcept = 0;

  // Returns how the panel is turned in the device for reading. The drawing code
  // turns a page back by this much to write it into the panel's rows.
  virtual core::PanelTurn ReadingTurn() const noexcept { return core::PanelTurn::kNone; }

  // Returns how many evenly spaced levels the panel shows, with black and white
  // among them: 4 if it has a gray pass (StartGrayRefresh()), and 2 otherwise.
  virtual std::uint32_t Levels() const noexcept { return 2; }

  // Returns how the controller keeps its planes. There is no default, because
  // neither way is right for every panel.
  virtual PlaneKeeping PlanesKept() const noexcept = 0;

  // Wakes the panel, sets it up, and makes both planes white. Call it before
  // anything else, and again after Sleep() or Stop(). It ends a refresh that an
  // earlier run of the program left in progress. Returns false if the panel
  // could not be set up.
  [[nodiscard]] virtual bool Start() noexcept = 0;

  // Writes one or more whole rows into a plane, each of Size().RowBytes()
  // bytes. The top bit of the first byte is the leftmost pixel, and a set bit
  // is white. Returns false, and writes nothing, if the panel is not started or
  // is busy, or if the rows do not fit.
  [[nodiscard]] virtual bool WriteRows(DisplayPlane plane, std::uint16_t firstRow,
                                       std::span<const std::uint8_t> rows) noexcept = 0;

  // Writes a window of a plane, and leaves the rest of the plane unchanged.
  // `data` holds the window's rows in order, packed as for WriteRows(). Fails
  // as WriteRows() does, and if the window does not fit
  // (DisplayWindow::Fits()).
  [[nodiscard]] virtual bool WriteWindow(DisplayPlane plane, DisplayWindow window,
                                         std::span<const std::uint8_t> data) noexcept = 0;

  // Reads whole rows of a plane, packed as for WriteRows(). Use it only to
  // check what the planes hold, because it is slow. Returns false if the panel
  // is busy, or if the driver cannot read the plane.
  [[nodiscard]] virtual bool ReadRows(DisplayPlane plane, std::uint16_t firstRow,
                                      std::span<std::uint8_t> rows) noexcept = 0;

  // Starts a refresh, whose end Busy() reports. Returns false if the panel is
  // not started or is busy, or if the controller did not begin the refresh. A
  // full or half refresh shows the new image whatever the old-image plane
  // holds.
  //
  // If a press of Power switched the device on, the first refresh may wait
  // until the reader has held the button for long enough. If the reader
  // released it too soon, a device on battery power switches off instead
  // (hw/power_on_hold.h).
  [[nodiscard]] virtual bool StartRefresh(core::RefreshMode mode, AfterRefresh after) noexcept = 0;

  // Starts the gray pass, whose end Busy() reports. Call it only after a
  // refresh that showed every gray of the picture as black.
  //
  // Before it, write the marks of the grays into the planes. A set bit in the
  // old-image plane marks a gray pixel, and a set bit in the new-image plane
  // marks that pixel as a dark gray. The pass moves the marked pixels from
  // black toward white, and leaves the others unchanged.
  //
  // After it, the planes do not hold the picture. Returns false when
  // StartRefresh() would, and on a panel that shows no grays.
  [[nodiscard]] virtual bool StartGrayRefresh(AfterRefresh after) noexcept {
    static_cast<void>(after);
    return false;
  }

  // Returns whether the panel is working. A busy panel accepts nothing new.
  virtual bool Busy() noexcept = 0;

  // Returns whether the driver failed to send a later command of an operation.
  // Check it when Busy() returns false. It stays true until the next Start().
  virtual bool Failed() const noexcept { return false; }

  // Starts to switch the drive voltages off, if they are on. Busy() reports the
  // end. The panel keeps its picture. Returns false if the panel is not started
  // or is busy, or if the controller did not begin.
  [[nodiscard]] virtual bool PowerOff() noexcept = 0;

  // Puts the controller into its lowest-power state. The panel keeps its
  // picture, but the controller loses its planes. If the drive voltages are on,
  // the driver first switches them off and waits, for a fraction of a second.
  // Returns false if the panel is busy or the controller could not enter sleep.
  [[nodiscard]] virtual bool Sleep() noexcept = 0;

  // Resets the controller, which ends its work and switches its drive voltages
  // off. A controller that stays busy accepts no command, so the driver uses
  // the reset line. Returns within a fifth of a second, except on the Eegoread
  // A4. Its driver can first wait for about three seconds, so that the
  // controller finishes its work and switches the voltages off by command.
  //
  // Afterward the controller is not started, the panel may show part of a
  // picture, and the planes are unknown. Does nothing to a controller that is
  // not started.
  virtual void Stop() noexcept = 0;

 protected:
  ~PlaneController() = default;  // Nobody destroys a panel through this interface.
};

}  // namespace bn::hw
