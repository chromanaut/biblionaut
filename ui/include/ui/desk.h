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

// What a screen draws with (docs/screens.md): the faces of the fonts image, the
// setting that chooses them for a text and the measure that measures it in them,
// the panel with the glyphs of the page that it shows, and the drawer of the
// reader's own pages, such as a menu.
//
// A device without PSRAM has memory for one glyph panel, so the screens that
// show a book and what surrounds it draw at one desk, one at a time. The screen
// that draws has the panel's list of glyphs, the faces that the image holds
// (draw::FontImage::Hold()) and the setting's choices to itself. Before
// another screen draws, finish or abandon panel work, restore any borrowed
// panel memory, detach the screen's picture data and release its faces as
// described in docs/screens.md.
//
// The parts are members that a screen uses directly. They refer to one another,
// so a desk cannot be copied. Used by one task.
struct Desk {
  // `fontBytes` holds the bytes of the fonts image (draw/font.h). All three
  // outlast the desk.
  Desk(core::Display& panelDisplay, core::Clock& clock, core::ByteMap& fontBytes) noexcept;
  Desk(const Desk&) = delete;
  Desk& operator=(const Desk&) = delete;
  ~Desk() = default;

  // Opens the fonts image, and then starts the panel, which allocates the
  // panel's memory. Returns false, and logs why to `stream` in a line that
  // begins with `who`, if the image is not a fonts image, the panel did not
  // start, or its memory could not be allocated. Call once.
  [[nodiscard]] bool Start(core::TraceStream& stream, std::string_view who) noexcept;

  // Chooses the faces for a screen's own pages, `margin` in from each edge: those
  // of the serif, or of the sans where the image has no serif. Returns false if it
  // has neither.
  [[nodiscard]] bool ChooseFaces(std::uint16_t margin) noexcept;

  // After the panel stops and the screen discards its layouts, detach its
  // pictures and forget the faces before another screen draws.
  void Release() noexcept;

  core::Display& display;
  core::ByteMap& fontMap;
  draw::FontImage fonts;
  layout::FaceMeasure measure;
  layout::FaceSetting setting;
  GlyphPanel panel;
  MenuDrawer drawer;
  // What the screens tell the reader while the device sleeps: how to wake it,
  // or that its battery is empty.
  core::WakeGesture wake = core::WakeGesture::kHold;
  bool batteryEmpty = false;
};

}  // namespace bn::ui
