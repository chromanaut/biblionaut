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

// The reader's screens drawn as a device draws them, for bn-pages screen:
// the book viewer's menu and its light's page, a page of controls, a note,
// the lines above and below a page, and what the device shows while it
// sleeps.
//
// The drawing uses the reader's own code, from the menu's lists
// (reader::BookMenu) to the glyph panel. This file makes up only what the
// lists hold: the books on the card, what the reader has chosen, and the
// words of the notes. The screens list-first to list-group are of made-up lists,
// which together have every kind of row and every state of a list's page.

namespace bn::tools {

// What a screen is drawn with. `fonts` holds the faces that `setting` and
// `measure` use to lay out its text. The reader has chosen
// `justification` for a book's lines, `hyphenator` breaks the words of a sample of
// text, if it is not null, and the screen's edges are `margin` in from the
// panel's. About shows `deviceName` as the device's name. With `touch`, the screen is drawn
// as it is once a finger has touched the panel; with `light`, the menu has the
// light; with `haptics`, the menu has the vibration motor's setting. With
// `wallClock` it has Date and time, and with
// `buttonRow`, the screen labels the buttons below the page.
struct ScreenSource {
  const draw::FontImage& fonts;
  layout::FaceSetting& setting;
  layout::FaceMeasure& measure;
  layout::Justification justification = layout::Justification::kAsTheBook;
  layout::Hyphenator* hyphenator = nullptr;
  std::uint16_t margin = 0;
  const char* deviceName = "";
  bool touch = false;
  bool light = false;
  bool haptics = false;
  bool wallClock = false;
  bool buttonRow = false;
};

// A rectangle of a screen, in the page's pixels, from `left` and `top` up to
// but not including `right` and `bottom`, and what a finger that lands
// anywhere in it does.
struct TapArea {
  std::int32_t left = 0;
  std::int32_t top = 0;
  std::int32_t right = 0;
  std::int32_t bottom = 0;
  std::string does;
};

// Draws the screen `name` on `panel`. With `source.touch`, `taps` gets what a
// tap does on every part of a list or a page of controls where it does
// something, from the top of the page down. It gets nothing for the screens
// of the book viewer's menu, which does not report where its parts are, nor
// for a screen that no tap acts on. Returns false, with the reason in `error`,
// if there is no such screen, in which case the reason lists the screens; if
// the screen needs a light or a clock that `source` lacks; or if there was not
// enough memory or the panel failed.
bool DrawScreen(const std::string& name, const ScreenSource& source, const ImagePanel& panel, PanelImage& image,
                std::vector<TapArea>& taps, std::string& error);

}  // namespace bn::tools
