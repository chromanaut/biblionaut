#pragma once

#include <cstdint>
#include <span>

#include "core/display.h"

// The interface to a panel without a controller chip. The firmware keeps two
// images of four levels for it (hw/level_frames.h): the image that the panel
// shows, and the next image. docs/panel-and-buttons.md (Panels driven by the
// processor) explains how such a panel refreshes.
//
// A refresh drives each pixel from its level in the first image to its level in
// the second, grays included. After a refresh that was sent in full, both
// images are the same. While the panel is not busy, the caller may write all or
// part of the next image. The rest of it stays unchanged.
//
// Pixels are in the panel's own orientation (ReadingTurn()).

namespace bn::hw {

// A panel and the code that drives it, which each port implements. One task
// uses it at a time.
class LevelController {
 public:
  virtual core::DisplaySize Size() const noexcept = 0;

  // Returns how the panel is turned in the device for reading.
  virtual core::PanelTurn ReadingTurn() const noexcept { return core::PanelTurn::kNone; }

  // Sets the panel up and makes both images white, although the panel may show
  // something else. Call it before anything else, and again after Sleep().
  // Returns false if the panel could not be set up.
  [[nodiscard]] virtual bool Start() noexcept = 0;

  // Returns the next image, for the caller to write into: Size().height rows of
  // LevelRowBytes(Size().width) bytes. Returns an empty span if the panel is
  // not started or is busy.
  virtual std::span<std::uint8_t> NextImage() noexcept = 0;

  // Starts a refresh, whose end Busy() reports. Returns false if the panel is
  // not started or is busy.
  [[nodiscard]] virtual bool StartRefresh(core::RefreshMode mode) noexcept = 0;

  // Returns whether a refresh is in progress. The caller must not touch the
  // next image until the refresh is over.
  virtual bool Busy() noexcept = 0;

  // Returns whether the last refresh was sent in full. Call it once Busy() is
  // false. If it returns false, the panel may show anything.
  virtual bool LastSent() const noexcept = 0;

  // Returns whether every row of the last refresh reached the panel in time.
  // Call it once Busy() is false. If a refresh was sent but this returns false,
  // some rows may show something other than the image, and a fast refresh would
  // not correct them.
  virtual bool LastExact() const noexcept { return true; }

  // Puts the panel into its lowest-power state, and discards the images.
  // Returns false if the panel is busy, or if its drive voltages could not be
  // switched off.
  [[nodiscard]] virtual bool Sleep() noexcept = 0;

 protected:
  ~LevelController() = default;  // Nobody destroys a panel through this interface.
};

}  // namespace bn::hw
