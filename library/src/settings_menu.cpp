#include "library/settings_menu.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "core/input.h"
#include "core/log_line.h"
#include "library/library_stats.h"
#include "library/library_tabs.h"
#include "settings/about.h"
#include "settings/device_menu.h"
#include "settings/license_page.h"
#include "ui/control_session.h"
#include "ui/glyph_panel.h"
#include "ui/menu.h"
#include "ui/menu_drawer.h"
#include "ui/menu_session.h"
#include "ui/screen_input.h"

namespace bn::reader {

void SettingsMenu::Open(bool hints, LibraryTab tab, LibraryStats stats) noexcept {
  ui::MenuSession& lists = menu_.Lists();
  lists.UseButtonRow(hints);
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
    const auto list = menu_.Lists().TheMenu().List();
    if (DeviceMenu::Has(list)) {
      device_.Entered(list);
    } else if (LibraryStats::Has(list)) {
      stats_.Entered();
    }
  }
  license_.Follow(menu_.IsOpen() ? std::optional(menu_.Lists().TheMenu().List()) : std::nullopt,
                  result == ui::Menu::Result::kEntered);
  return markGone && result == ui::Menu::Result::kNothing ? ui::Menu::Result::kMoved : result;
}

void SettingsMenu::TakeEvent(const core::InputEvent& event) noexcept {
  SyncLight();
  menu_.TakeEvent(event);
}

void SettingsMenu::Draw(ui::MenuDrawer& drawer, ui::GlyphPanel& panel, std::uint16_t margin) noexcept {
  if (license_.Has(menu_.Lists().TheMenu().List())) {
    license_.Prepare(drawer, panel, margin, menu_.Lists().ListFrame());
  }
  menu_.Draw(drawer, panel, margin);
}

void SettingsMenu::AddShown(core::LogLine& line) const noexcept {
  const ui::Menu& lists = menu_.Lists().TheMenu();
  if (license_.Has(lists.List())) {
    license_.AddShown(line, lists.ShownPage().first);
    return;
  }
  line.Text(menu_.Title()).Text(", the mark on ").Number(menu_.Mark() + 1);
}

void SettingsMenu::SyncLight() noexcept {
  // Only the first list and the light's page show the state of the light.
  const bool says = menu_.PageOpen() ? device_.LightOpen() : menu_.Lists().TheMenu().List() == DeviceMenu::kSettings;
  if (says && device_.SyncLight()) {
    menu_.NoteChange();
  }
}

std::string SettingsMenu::MenuTitle(std::uint16_t list) const {
  if (license_.Has(list)) {
    return std::string(license_.Title());
  }
  if (LibraryStats::Has(list)) {
    return stats_.Title(list);
  }
  switch (list) {
    case DeviceMenu::kSettings:
      return "Settings";
    case kAbout:
      return "About";
    default:
      return device_.Title(list);
  }
}

std::size_t SettingsMenu::MenuCount(std::uint16_t list) const {
  if (list == kAbout) {
    return AboutCount(about_);
  }
  if (LibraryStats::Has(list)) {
    return stats_.Count(list);
  }
  if (license_.Has(list)) {
    return license_.Lines();
  }
  return device_.Count(list) + (list == DeviceMenu::kSettings ? 1 : 0);
}

ui::MenuItem SettingsMenu::MenuItemAt(std::uint16_t list, std::size_t index) const {
  if (list == kAbout) {
    return license_.AboutItemAt(about_, index);
  }
  if (LibraryStats::Has(list)) {
    return stats_.ItemAt(list, index);
  }
  if (license_.Has(list)) {
    return {.kind = ui::MenuItem::Kind::kText};
  }
  if (IsAbout(list, index)) {
    return {.kind = ui::MenuItem::Kind::kList, .list = kAbout};
  }
  return device_.ItemAt(list, DeviceIndex(list, index));
}

ui::MenuText SettingsMenu::MenuTextAt(std::uint16_t list, std::size_t index) const {
  if (list == kAbout) {
    return license_.AboutTextAt(about_, index);
  }
  if (LibraryStats::Has(list)) {
    return stats_.TextAt(list, index);
  }
  if (license_.Has(list)) {
    return {.label = license_.LineAt(index)};
  }
  if (IsAbout(list, index)) {
    return {.label = MenuTitle(kAbout), .opens = true};
  }
  return device_.TextAt(list, DeviceIndex(list, index));
}

ui::MenuHeading SettingsMenu::MenuHeadingAt(std::uint16_t list, std::size_t index) const {
  if (list == LibraryStats::kStats) {
    return stats_.HeadingAt(index);
  }
  return list == kAbout ? AboutHeadingAt(about_, index) : ui::MenuHeading{};
}

std::string_view SettingsMenu::MenuVerb(std::uint16_t list) const {
  const std::size_t mark = menu_.Lists().TheMenu().Mark();
  if (list == kAbout) {
    return LicensePage::AboutVerb(about_, mark);
  }
  if (list == LibraryStats::kGoal || list == LibraryStats::kResetAll) {
    return "Choose";
  }
  if (LibraryStats::Has(list)) {
    return stats_.ItemAt(list, mark).kind == ui::MenuItem::Kind::kList ? "Open" : "Done";
  }
  // A license text has nothing to choose.
  return license_.Has(list) ? std::string_view{} : device_.Verb(list, mark);
}

std::string_view SettingsMenu::MenuLeave(std::uint16_t list) const {
  return list == DeviceMenu::kSettings || list == LibraryStats::kStats ? kLibraryTabs.front()
                                                                       : MenuSource::MenuLeave(list);
}

ui::MenuAfter SettingsMenu::MenuChoose(std::uint16_t list, std::size_t index) {
  if (LibraryStats::Has(list)) {
    return stats_.Choose(list, index);
  }
  const ui::MenuAfter after = device_.Choose(list, DeviceIndex(list, index));
  choiceMade_ = true;
  // After a choice of Sleep, DeviceMenu returns kClose, which closes the book's
  // menu. This menu stays open, because the application can refuse to sleep.
  return after == ui::MenuAfter::kClose ? ui::MenuAfter::kStay : after;
}

ui::MenuAfter SettingsMenu::MenuToggle(std::uint16_t list, std::size_t index) {
  if (device_.Toggle(list, DeviceIndex(list, index))) {
    choiceMade_ = true;
  }
  return ui::MenuAfter::kStay;
}

void SettingsMenu::PageDid(std::uint16_t /*page*/, const ui::ControlSession::Done& done) { device_.SetLight(done); }

}  // namespace bn::reader
