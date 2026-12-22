#pragma once

#include <cstdint>
#include <string>

#include "draw/font.h"
#include "image_panel.h"
#include "layout/face_measure.h"
#include "layout/face_setting.h"
#include "layout/hyphenator.h"
#include "layout/reading_choices.h"

// The reader's screens drawn as a device draws them, for bn-pages screen:
// the book viewer's menu and its light's page, a page of controls, a note,
// the lines above and below a page, and what the device shows while it
// sleeps.
//
// The drawing uses the reader's own code, from the menu's lists
// (reader::BookMenu) to the glyph panel. This file makes up only what the
// lists hold: the books on the card, what the reader has chosen, and the
// words of the notes.

namespace bn::tools {

// What a screen is drawn with. `fonts` holds the faces that `setting` and
// `measure` lay out its text in, in the typeface `kind`, the reader has chosen
// `justification` for a book's lines, `hyphenator` breaks the words of a sample of
// text, if it is not null, and the screen's edges are `margin` in from the
// panel's. With `touch`, the screen is drawn
// as it is once a finger has touched the panel; with `light`, the menu has the
// light; with `haptics`, the menu has the vibration motor's setting; and with
// `buttonRow`, the screen labels the buttons below the page.
struct ScreenSource {
  const draw::FontImage& fonts;
  layout::FaceSetting& setting;
  layout::FaceMeasure& measure;
  draw::FaceRole kind = draw::FaceRole::kSerif;
  layout::Justification justification = layout::Justification::kAsTheBook;
  layout::Hyphenator* hyphenator = nullptr;
  std::uint16_t margin = 0;
  bool touch = false;
  bool light = false;
  bool haptics = false;
  bool buttonRow = false;
};

// Draws the screen `name` on `panel`. Returns false, with the reason in
// `error`, if there is no such screen, in which case the reason lists the
// screens; if the screen is the light's page and `source` has no light; or if
// there was not enough memory or the panel failed.
bool DrawScreen(const std::string& name, const ScreenSource& source, const ImagePanel& panel, PanelImage& image,
                std::string& error);

}  // namespace bn::tools
