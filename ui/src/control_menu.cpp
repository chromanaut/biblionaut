#include "ui/control_menu.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <utility>

#include "core/input.h"
#include "ui/actions.h"
#include "ui/control_session.h"
#include "ui/controls.h"
#include "ui/glyph_panel.h"
#include "ui/menu.h"
#include "ui/menu_drawer.h"
#include "ui/screen_input.h"

namespace bn::ui {

void ControlMenu::Open(std::uint16_t top) noexcept {
  page_.Close();
  session_.TheMenu().Open(top);
  session_.ForgetDrawn();
  drawnPage_ = 0;
}

void ControlMenu::Close() noexcept {
  page_.Close();
  session_.TheMenu().Close();
}

Menu::Result ControlMenu::Take(const ScreenPress& press) noexcept {
  if (!PageOpen()) {
    return session_.Take(press);
  }
  const std::uint16_t page = page_.Number();  // The press may close it.
  const ControlSession::Done done = page_.Take(press);
  source_.PageDid(page, done);
  if (done.result == ControlPage::Result::kLeft) {
    return Menu::Result::kLeft;
  }
  return done.redraw ? Menu::Result::kMoved : Menu::Result::kNothing;
}

void ControlMenu::TakeEvent(const core::InputEvent& event) noexcept {
  if (!PageOpen()) {
    return;
  }
  const std::uint16_t page = page_.Number();
  const ControlSession::Done done = page_.TakeEvent(event);
  source_.PageDid(page, done);
  changed_ = changed_ || done.redraw;
}

MenuGestures ControlMenu::Gestures() const noexcept {
  if (!IsOpen()) {
    return {};
  }
  return PageOpen() ? page_.Gestures() : session_.Gestures();
}

bool ControlMenu::Draw(MenuDrawer& drawer, GlyphPanel& panel, std::uint16_t margin, const TextSample& sample) noexcept {
  changed_ = false;
  const std::uint16_t before = std::exchange(drawnPage_, PageOpen() ? page_.Number() : std::uint16_t{0});
  if (!PageOpen()) {
    return session_.Draw(drawer, panel, margin) || before != 0;
  }
  const std::string title = Title();
  const std::size_t count = Count();
  // This list builds each row's text in place. A loop that moves the strings
  // into the array would need about 650 more bytes of flash.
  const auto text = [this, count](std::size_t row) { return row < count ? TextAt(row) : MenuText{}; };
  const std::array rows = {text(0), text(1), text(2), text(3)};
  static_assert(rows.size() == ControlSession::kMostControls);
  page_.Draw(drawer, panel, margin,
             {.title = title,
              .rows = std::span(rows).first(count),
              .leave = source_.PageLeave(page_.Number()),
              .sample = sample});
  return drawnPage_ != before;
}

std::string ControlMenu::Title() const {
  return PageOpen() ? source_.PageTitle(page_.Number()) : source_.MenuTitle(session_.TheMenu().List());
}

std::size_t ControlMenu::Count() const {
  return PageOpen() ? page_.Controls().size() : source_.MenuCount(session_.TheMenu().List());
}

MenuText ControlMenu::TextAt(std::size_t row) const {
  return PageOpen() ? source_.PageTextAt(page_.Number(), row) : source_.MenuTextAt(session_.TheMenu().List(), row);
}

}  // namespace bn::ui
