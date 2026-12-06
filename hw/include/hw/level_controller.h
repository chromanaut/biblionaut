#pragma once

#include <cstdint>
#include <span>

#include "core/display.h"

// A panel whose controller is the firmware itself and keeps two images in
// four levels, two bits a pixel (hw/level_frames.h): the image the panel
// shows, and the image the next refresh is to show. A refresh drives each
// pixel from its level in the one to its level in the other, and shows a
// picture's grays with it: there is no gray pass. The T5's panel is one
// (t5/panel_controller.h).
//
// After every refresh that was sent, the image shown is the one that was
// next: a refresh copies it over. The next image is the caller's to write,
// whole or in part, while the panel is not busy; it keeps what was written
// until it is written again.
//
// Pixels are in the panel's own orientation, as a PlaneController's are.

namespace bn::hw {

// One panel. Implemented by a port. Not for use from two tasks at once.
class LevelController {
 public:
  virtual core::DisplaySize Size() const noexcept = 0;

  // How the panel is turned in the device, to be read (core/display.h).
  virtual core::PanelTurn ReadingTurn() const noexcept { return core::PanelTurn::kNone; }

  // Wakes the panel and prepares it: both images white, whatever the panel
  // shows. Call before anything else, and again after Sleep(). Returns false
  // if the panel could not be set up.
  [[nodiscard]] virtual bool Start() noexcept = 0;

  // The image the next refresh is to show, to write into: Size().height rows
  // of LevelRowBytes(Size().width) bytes. Empty while the panel is not
  // started or is busy.
  virtual std::span<std::uint8_t> NextImage() noexcept = 0;

  // Starts a refresh of `mode` from the image shown to the next, and returns
  // at once; Busy() says when it is over, and LastSent() whether it was
  // sent. Returns false, starting nothing, if the panel is not started or is
  // busy.
  [[nodiscard]] virtual bool StartRefresh(core::RefreshMode mode) noexcept = 0;

  // True while a refresh is under way; the next image takes nothing then.
  virtual bool Busy() noexcept = 0;

  // Whether the last refresh, once Busy() is false, was sent. One that was
  // not may have been sent in part, and the panel shows what is not known.
  virtual bool LastSent() const noexcept = 0;

  // Puts the panel into its lowest-power state. The images are given up:
  // Start() begins again with both white. Returns false if the panel is busy.
  [[nodiscard]] virtual bool Sleep() noexcept = 0;

 protected:
  ~LevelController() = default;  // Never destroyed through the interface.
};

}  // namespace bn::hw
