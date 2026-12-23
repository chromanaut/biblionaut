#include "reader/menu_session.h"

#include <cstdint>

#include "reader/actions.h"
#include "reader/book_input.h"
#include "reader/glyph_panel.h"
#include "reader/menu.h"
#include "reader/menu_drawer.h"

namespace bn::reader {

MenuTap MenuSession::TapOf(const BookPress& touch) const noexcept {
  if (touch.swipe != Swipe::kNone) {
    return spots_.ForSwipe(touch.swipe);
  }
  const Pixel pixel = PixelAt(touch.across, touch.down);
  return spots_.At(pixel.x, pixel.y);
}

Menu::Result MenuSession::Take(const BookPress& press) noexcept {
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

MenuSession::Pixel MenuSession::PixelAt(std::uint16_t across, std::uint16_t down) const noexcept {
  constexpr std::int32_t kWhole = 1000;
  return {.x = across * std::int32_t{pageWidth_} / kWhole, .y = down * std::int32_t{pageHeight_} / kWhole};
}

}  // namespace bn::reader
