#include "ui/menu_session.h"

#include <cstdint>

#include "ui/actions.h"
#include "ui/glyph_panel.h"
#include "ui/menu.h"
#include "ui/menu_drawer.h"
#include "ui/part_spots.h"
#include "ui/screen_input.h"

namespace bn::ui {

MenuTap MenuSession::TapOf(const ScreenPress& touch) const noexcept {
  if (touch.swipe != Swipe::kNone) {
    return spots_.ForSwipe(touch.swipe);
  }
  const PagePixel pixel = PixelAt(touch.across, touch.down);
  return spots_.At(pixel.x, pixel.y);
}

Menu::Result MenuSession::Take(const ScreenPress& press) noexcept {
  if (press.touch) {
    return menu_.Tap(TapOf(press));
  }
  const bool appeared = NotePress();
  const bool leaves = press.action == Action::kBack || press.action == Action::kMenu;
  const Menu::Result result = leaves && !frame_.back ? Menu::Result::kNothing : menu_.Act(press.action);
  return appeared && result == Menu::Result::kNothing ? Menu::Result::kMoved : result;
}

void MenuSession::Draw(MenuDrawer& drawer, GlyphPanel& panel, std::uint16_t margin) noexcept {
  UsePage(panel);
  spots_ = drawer.Draw(menu_, panel, margin, frame_);
  menu_.UseRoom(spots_.room);
}

}  // namespace bn::ui
