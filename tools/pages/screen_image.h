#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "draw/font.h"
#include "image_panel.h"
#include "layout/face_measure.h"
#include "layout/face_setting.h"
#include "layout/hyphenator.h"
#include "layout/reading_choices.h"

// Draws the firmware's screens as a device shows them, for bn-pages screen
// (docs/pages.md, Drawing a screen). The firmware's own code draws them, from
// the menus to the glyph panel. This file supplies only sample contents, such
// as the books on the card, the reader's settings, and the text of a note.

namespace bn::tools {

// The fonts, the reader's settings, and the device that DrawScreen() draws a
// screen for.
struct ScreenSource {
  // The faces that `setting` and `measure` use.
  const draw::FontImage& fonts;
  layout::FaceSetting& setting;
  layout::FaceMeasure& measure;
  // The alignment that the reader chose for a book's lines.
  layout::Justification justification = layout::Justification::kAsTheBook;
  // Breaks the words of sample text. May be null.
  layout::Hyphenator* hyphenator = nullptr;
  // The space between the panel's edges and the screen's contents, in pixels.
  std::uint16_t margin = 0;
  // The device's name, as About shows it.
  const char* deviceName = "";
  bool light = false;      // The menu has the front light's settings.
  bool haptics = false;    // The menu has the vibration motor's setting.
  bool wallClock = false;  // The menu has Date and time.
  // The screen labels a row of buttons below the page. Otherwise, the screen
  // looks as on a device with a touch panel.
  bool buttonRow = false;
};

// An area of a screen where every tap does the same thing. The edges are in the
// page's pixels, and the area excludes `right` and `bottom`.
struct TapArea {
  std::int32_t left = 0;
  std::int32_t top = 0;
  std::int32_t right = 0;
  std::int32_t bottom = 0;
  std::string does;  // The tap's effect, as --parts prints it.
};

// Draws the screen `name` on `panel`. Without `source.buttonRow`, adds the
// screen's tap areas to `taps`, from the top of the page down. The screens of
// the book viewer's menu add none, because reader::BookMenu does not report
// where its parts are.
//
// Returns false, with the reason in `error`, if `source` lacks the light or the
// clock that the screen needs, if memory runs out, or if the panel fails. It
// also returns false for an unknown name, and `error` then lists the screens.
bool DrawScreen(const std::string& name, const ScreenSource& source, const ImagePanel& panel, PanelImage& image,
                std::vector<TapArea>& taps, std::string& error);

}  // namespace bn::tools
