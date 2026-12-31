#include "reader/settings_menu.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "core/input.h"
#include "reader/device_menu.h"
#include "reader/library_stats.h"
#include "reader/library_tabs.h"
#include "ui/control_session.h"
#include "ui/menu.h"
#include "ui/menu_session.h"
#include "ui/screen_input.h"

namespace bn::reader {

void SettingsMenu::Open(bool touch, bool hints, LibraryTab tab, LibraryStats stats) noexcept {
  ui::MenuSession& lists = menu_.Lists();
  lists.UseFrame({.touch = touch, .hints = hints, .mark = !touch, .back = true});
  lists.UseTabs(TabsOver(tab));
  if (tab == LibraryTab::kStats) {
    stats_ = stats;
    menu_.Open(LibraryStats::kStats);
    return;
  }
  device_.Open();
  static_cast<void>(device_.SyncLight());
  menu_.Open(DeviceMenu::kSettings);
}

ui::Menu::Result SettingsMenu::Take(const ui::ScreenPress& press) noexcept {
  const bool markGone = press.touch && menu_.Lists().NoteTouch();
  const ui::Menu::Result result = menu_.Take(press);
  if (result == ui::Menu::Result::kEntered) {
    device_.Entered(menu_.Lists().TheMenu().List());
  }
  return markGone && result == ui::Menu::Result::kNothing ? ui::Menu::Result::kMoved : result;
}

void SettingsMenu::TakeEvent(const core::InputEvent& event) noexcept {
  SyncLight();
  menu_.TakeEvent(event);
}

void SettingsMenu::SyncLight() noexcept {
  // Only the first list and the light's page say where the light is.
  const bool says = menu_.PageOpen() ? device_.LightOpen() : menu_.Lists().TheMenu().List() == DeviceMenu::kSettings;
  if (says && device_.SyncLight()) {
    menu_.NoteChange();
  }
}

std::string SettingsMenu::MenuTitle(std::uint16_t list) const {
  if (list == LibraryStats::kStats) {
    return "Reading statistics";
  }
  if (list == LibraryStats::kHistory) {
    return LibraryStats::kHistoryTitle;
  }
  return list == DeviceMenu::kSettings ? "Settings" : device_.Title(list);
}

std::string_view SettingsMenu::MenuLeave(std::uint16_t list) const {
  return list == DeviceMenu::kSettings || list == LibraryStats::kStats ? kLibraryTabs.front()
                                                                       : MenuSource::MenuLeave(list);
}

ui::MenuAfter SettingsMenu::MenuChoose(std::uint16_t list, std::size_t index) {
  if (list == LibraryStats::kStats) {
    return ui::MenuAfter::kClose;
  }
  if (list == LibraryStats::kHistory) {
    return ui::MenuAfter::kUp;
  }
  const ui::MenuAfter after = device_.Choose(list, index);
  choiceMade_ = true;
  // In a book, switching the light returns to the page. Here it returns to the
  // list, whose row then says what the light does next.
  return after == ui::MenuAfter::kClose ? ui::MenuAfter::kStay : after;
}

void SettingsMenu::PageDid(std::uint16_t /*page*/, const ui::ControlSession::Done& done) { device_.SetLight(done); }

}  // namespace bn::reader
