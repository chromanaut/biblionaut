#pragma once

#include <cstdint>
#include <span>

#include "core/display.h"

// A panel whose controller is the firmware itself, which keeps two images in
// four levels, two bits per pixel (hw/level_frames.h): the image the panel
// shows, and the image the next refresh will show. A refresh drives each
// pixel from its level in the first image to its level in the second, and
// shows a picture's grays in the same refresh: there is no gray pass. The
// T5's panel is one (t5/panel_controller.h).
//
// After every refresh that was sent, the image shown is the image that was
// next, because the refresh copies it over. The caller may write the next
// image, whole or in part, while the panel is not busy. The next image keeps
// what was written until the caller writes it again.
//
// Pixels are in the panel's own orientation, as a PlaneController's are.

namespace bn::hw {

// One panel. A port implements it. Not for use from two tasks at once.
class LevelController {
 public:
  virtual core::DisplaySize Size() const noexcept = 0;

  // How the panel is turned in the device for reading (core/display.h).
  virtual core::PanelTurn ReadingTurn() const noexcept { return core::PanelTurn::kNone; }

  // Wakes the panel and prepares it: both images white, whatever the panel
  // shows. Call before anything else, and again after Sleep(). Returns false
  // if the panel could not be set up.
  [[nodiscard]] virtual bool Start() noexcept = 0;

  // The image that the next refresh will show, for the caller to write into:
  // Size().height rows of LevelRowBytes(Size().width) bytes. Returns an empty
  // span while the panel is not started or is busy.
  virtual std::span<std::uint8_t> NextImage() noexcept = 0;

  // Starts a refresh of `mode` from the image shown to the next, and returns
  // at once. Busy() reports when it is over, and LastSent() whether it was
  // sent. Returns false, and starts nothing, if the panel is not started or
  // is busy.
  [[nodiscard]] virtual bool StartRefresh(core::RefreshMode mode) noexcept = 0;

  // True while a refresh is under way; nothing can be written into the next
  // image then.
  virtual bool Busy() noexcept = 0;

  // Whether the last refresh was sent, once Busy() is false. A refresh that
  // was not sent may have been sent in part, and then what the panel shows
  // is not known.
  virtual bool LastSent() const noexcept = 0;

  // Whether every row of the last refresh reached the panel in time, once
  // Busy() is false. If a few did not, the refresh still counts as sent, but
  // those rows may show something other than the image, and a refresh that
  // depends on what the panel shows would leave them wrong.
  virtual bool LastExact() const noexcept { return true; }

  // Puts the panel into its lowest-power state. The images are discarded:
  // Start() begins again with both white. Returns false if the panel is
  // busy, or if its drive voltages could not be switched off.
  [[nodiscard]] virtual bool Sleep() noexcept = 0;

 protected:
  ~LevelController() = default;  // Never destroyed through the interface.
};

}  // namespace bn::hw
