#pragma once

#include <cstdint>
#include <string_view>

#include "core/byte_map.h"
#include "core/clock.h"
#include "core/display.h"
#include "core/power.h"
#include "core/trace_stream.h"
#include "draw/font.h"
#include "layout/face_measure.h"
#include "layout/face_setting.h"
#include "ui/glyph_panel.h"
#include "ui/menu_drawer.h"

namespace bn::ui {

// Holds what a screen draws with: the fonts image, the setting and the measure
// for its faces, the glyph panel, and the menu drawer. Screens use these
// members directly.
//
// A device without PSRAM has memory for only one glyph panel, so several
// screens share a desk, and only one of them uses it at a time. Before another
// screen draws, do the steps in docs/screens.md (Passing the desk to another
// screen), and then call Release().
//
// The members refer to one another, so a desk cannot be copied. Used by one
// task.
struct Desk {
  // `fontBytes` holds the bytes of the fonts image (draw/font.h). All three
  // must outlast the desk.
  Desk(core::Display& panelDisplay, core::Clock& clock, core::ByteMap& fontBytes) noexcept;
  Desk(const Desk&) = delete;
  Desk& operator=(const Desk&) = delete;
  ~Desk() = default;

  // Opens the fonts image, and then starts the panel, which allocates the
  // memory for a page. If either fails, returns false and logs the reason in a
  // line that begins with `who`. Call once.
  [[nodiscard]] bool Start(core::TraceStream& stream, std::string_view who) noexcept;

  // Chooses the faces for a screen's own pages, with a margin of `margin`
  // pixels: the serif, or the sans if the image has no serif. Returns false if
  // the image has neither.
  [[nodiscard]] bool ChooseFaces(std::uint16_t margin) noexcept;

  // Clears the panel's list, detaches the screen's pictures, and releases all
  // faces. The panel must be at rest.
  void Release() noexcept;

  core::Display& display;
  core::ByteMap& fontMap;
  draw::FontImage fonts;
  layout::FaceMeasure measure;
  layout::FaceSetting setting;
  GlyphPanel panel;
  MenuDrawer drawer;
  // These choose the message that the panel shows while the device sleeps: how
  // to wake the device, or, if `batteryEmpty` is true, that the battery is
  // empty.
  core::WakeGesture wake = core::WakeGesture::kHold;
  bool batteryEmpty = false;
};

}  // namespace bn::ui
