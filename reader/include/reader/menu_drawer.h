#pragma once

#include <cstdint>
#include <span>
#include <string_view>

#include "draw/font.h"
#include "layout/face_measure.h"
#include "layout/face_setting.h"
#include "layout/line_placer.h"
#include "reader/glyph_panel.h"
#include "reader/menu.h"

namespace bn::reader {

// Draws the list a menu (reader/menu.h) shows as a page of its own, placed
// in a glyph panel (reader/glyph_panel.h), for any screen that has a menu.
//
// Its text is set in the faces the screen reads in, as a paragraph that
// says nothing of how it is set: the list's title in bold at the top, with
// a line under it, and then as many of its items as there is room for, a
// line and a half apart and indented by a line's height, the window of them
// that holds the mark (Menu::FirstShown()); a square of ink before the item
// marked, and an option in force in bold. A label too long for the page is
// cut where its next glyph would pass the right margin.
//
// The line and the square are pieces of one strip all ink, made in the
// bytes the screen gives for the page's own pictures, which the panel
// places them from (GlyphPanel::UseOwnPictures()): 255 pixels wide and as
// thick as the square, a few hundred bytes. With no room for it there they
// are not drawn.
//
// A list is drawn at once, in one call: its rows are as many as the page
// has room for, and each is a label of the screen's.
class MenuDrawer final : private layout::GlyphSink {
 public:
  // `setting` sets text as the screen reads it, in the faces `measure`
  // measures; both have to outlast the drawer.
  MenuDrawer(layout::FaceSetting& setting, layout::FaceMeasure& measure) noexcept;

  // Draws the list `menu` shows into `panel`, which is cleared first, `margin`
  // in from each edge of its page, the strip of ink made in `own`, which has
  // to stay as it is until the panel has shown the page or let it go. The
  // menu has to be open.
  void Draw(const Menu& menu, GlyphPanel& panel, std::span<std::uint8_t> own, std::uint16_t margin) noexcept;

 private:
  // Places `text` in `style`, its first glyph's pen at `pen` and its
  // baseline at `baseline`: as much of it as fits before the right margin.
  void PlaceText(std::string_view text, std::int32_t pen, std::int32_t baseline, std::uint16_t style) noexcept;
  // Places ink `width` pixels long and `thickness` thick, its left end at
  // `left` and its top at `top`, in as many pieces of the strip as it takes.
  void PlaceInk(std::int32_t left, std::int32_t top, std::uint32_t width, std::uint8_t thickness) noexcept;
  void OnGlyph(const draw::Glyph& glyph, std::int32_t pen, std::int32_t rise) noexcept override;
  void OnStep(const layout::GlyphSink::Step& step) noexcept override;

  layout::FaceSetting& setting_;
  layout::LinePlacer placer_;
  GlyphPanel* panel_ = nullptr;
  std::int32_t baseline_ = 0;      // Of the text being placed,
  std::int32_t clipRight_ = 0;     // and the edge no glyph of it passes.
  std::uint8_t inkThickness_ = 0;  // The strip's, at the start of the own bytes: 0 for none.
};

}  // namespace bn::reader
