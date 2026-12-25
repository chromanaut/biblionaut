#pragma once

#include <cstdint>
#include <utility>

#include "reader/actions.h"
#include "reader/book_input.h"
#include "reader/glyph_panel.h"
#include "reader/menu.h"
#include "reader/menu_drawer.h"
#include "reader/part_spots.h"

namespace bn::reader {

// A menu (reader/menu.h) as a screen shows and uses it: the menu, how its page
// is used, where the drawer last drew the parts of its list, and the step from
// a press, a tap or a swipe that waited (reader/book_input.h) to the menu. The
// library and the book viewer's menu each have one.
//
// The screen decides when a press may act and when the list is drawn, and what
// to do about each result. A tap acts on what Draw() last drew, so it lands on
// nothing until the first Draw(), and after ForgetDrawn().
class MenuSession final {
 public:
  // `source` outlasts the session.
  explicit MenuSession(MenuSource& source) noexcept : menu_(source) {}

  Menu& TheMenu() noexcept { return menu_; }
  const Menu& TheMenu() const noexcept { return menu_; }

  // How the page is used: whether a finger has touched the panel, whether the
  // device has a row of buttons to label, whether the marked row shows, and
  // whether the top list has a screen to go back to. Without one, Back and Menu
  // do no more than show the mark.
  const MenuDrawer::Frame& Frame() const noexcept { return frame_; }
  void UseFrame(const MenuDrawer::Frame& frame) noexcept { frame_ = frame; }
  // Whether the device has a row of buttons.
  void UseButtonRow(bool has) noexcept { frame_.hints = has; }
  // Records that a finger has touched the panel: from then on the page is drawn
  // for a touch screen, and without the mark until a button is pressed. Returns
  // whether the mark showed until then. A screen calls it when a finger lands,
  // or when it acts on the touch: Take() does not.
  bool NoteTouch() noexcept {
    frame_.touch = true;
    return std::exchange(frame_.mark, false);
  }
  // Records a button's press, from which on the mark shows. Returns whether the
  // mark was hidden until then. Take() calls it.
  bool NotePress() noexcept { return !std::exchange(frame_.mark, true); }

  // The gestures that a finger can make on the list last drawn.
  MenuGestures Gestures() const noexcept { return spots_.Gestures(); }
  // What a touch or a swipe is on in the list last drawn.
  MenuTap TapOf(const BookPress& touch) const noexcept;
  // Acts on `press`: a touch or a swipe on what it is on (TapOf()), and a
  // button's press as its action. Returns what the menu did, or kMoved where a
  // press did nothing but show the mark.
  Menu::Result Take(const BookPress& press) noexcept;

  // Draws the page of the list that the menu shows (MenuDrawer::Draw()), and
  // keeps where its parts are and how much room its rows have. The menu must be
  // open.
  void Draw(MenuDrawer& drawer, GlyphPanel& panel, std::uint16_t margin) noexcept;
  // The panel is to show something other than the list last drawn.
  void ForgetDrawn() noexcept { spots_ = {}; }
  const MenuDrawer::Spots& Spots() const noexcept { return spots_; }

  // The pixel of the page that a finger `across` and `down` it, in thousandths,
  // is on (PixelUnder()). The page is the one that `panel` had at the last
  // Draw() or UsePage(), which a screen calls before it draws a page of its own
  // in place of the list.
  PagePixel PixelAt(std::uint16_t across, std::uint16_t down) const noexcept {
    return PixelUnder(across, down, pageWidth_, pageHeight_);
  }
  void UsePage(const GlyphPanel& panel) noexcept {
    pageWidth_ = panel.PageWidth();
    pageHeight_ = panel.PageHeight();
  }

 private:
  Menu menu_;
  MenuDrawer::Frame frame_;
  MenuDrawer::Spots spots_;
  std::uint16_t pageWidth_ = 0;
  std::uint16_t pageHeight_ = 0;
};

}  // namespace bn::reader
