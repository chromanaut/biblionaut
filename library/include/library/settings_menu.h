#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "core/input.h"
#include "core/log_line.h"
#include "core/trace_stream.h"
#include "library/library_stats.h"
#include "library/library_tabs.h"
#include "settings/about.h"
#include "settings/device_menu.h"
#include "settings/device_settings.h"
#include "settings/license_page.h"
#include "ui/control_menu.h"
#include "ui/control_session.h"
#include "ui/glyph_panel.h"
#include "ui/menu.h"
#include "ui/menu_drawer.h"
#include "ui/screen_input.h"

namespace bn::reader {

// The menu of the Settings and Stats tabs beside the library, with the tabs over
// the first list of each. Settings has the device's settings
// (settings/device_menu.h) and About (settings/about.h), whose projects open
// their license texts (settings/license_page.h). Date and time comes last,
// after About, as in the book's menu (reader/book_menu.h). Stats
// (library/library_stats.h) shows reading history and lets the reader set a
// goal or clear the history.
// The settings screen and the desktop preview both show these menus.
//
// A setting applies at once. The menu stays open whatever the reader chooses:
// only Back, or a tab, leaves it.
class SettingsMenu final : private ui::ControlMenuSource {
 public:
  // The settings, the stream and what `about` points to outlast it.
  SettingsMenu(DeviceSettings& settings, const AboutDevice& about, core::TraceStream& stream) noexcept
      : device_(settings, menu_.Page(), stream), about_(about) {}

  // Opens the menu at its first row. `touch` is whether the reader last used the
  // screen, and not a button, and `hints` whether the device has a row of buttons.
  void Open(bool touch, bool hints, LibraryTab tab = LibraryTab::kSettings, LibraryStats stats = {}) noexcept;
  // The menu, to ask what it shows. Draw(), Take() and TakeEvent() draw it and
  // act on presses and events.
  ui::ControlMenu& Shown() noexcept { return menu_; }
  const ui::ControlMenu& Shown() const noexcept { return menu_; }

  // Acts on a press that waited for the panel, or on an event as it comes, as
  // ui::ControlMenu does. Take() returns kMoved also where a touch only took the
  // mark away.
  ui::Menu::Result Take(const ui::ScreenPress& press) noexcept;
  void TakeEvent(const core::InputEvent& event) noexcept;
  // Draws the list or the page of controls that is open into `panel` with
  // `drawer`, `margin` in from each edge.
  void Draw(ui::MenuDrawer& drawer, ui::GlyphPanel& panel, std::uint16_t margin) noexcept;
  // Adds to `line` what Draw() drew: the title and the mark, or for a license text
  // its lines.
  void AddShown(core::LogLine& line) const noexcept;
  // Records a change if a key has switched the light since the menu last said
  // where it is. Call at each turn.
  void SyncLight() noexcept;
  // Device settings chosen since ChoiceSaved(), including opening the light's
  // page. The Stats tab saves its own changes immediately.
  bool ChoiceMade() const noexcept { return choiceMade_; }
  void ChoiceSaved() noexcept { choiceMade_ = false; }

 private:
  // The lists that are neither the device's (DeviceMenu::List) nor the reading
  // statistics (LibraryStats): About, and the license texts of its credits
  // (LicensePage).
  static constexpr std::uint16_t kAbout = 0;
  static constexpr std::uint16_t kLicenses = 0x40;
  static_assert(!LibraryStats::Has(kAbout) && LibraryStats::kResetAll < kLicenses && kLicenses < DeviceMenu::kSettings);
  // Where About is in the first list: after the device's settings, except for Date
  // and time, the last of them, which comes after it.
  std::size_t AboutRow() const noexcept { return device_.Count(DeviceMenu::kSettings) - (device_.HasClock() ? 1 : 0); }
  bool IsAbout(std::uint16_t list, std::size_t index) const noexcept {
    return list == DeviceMenu::kSettings && index == AboutRow();
  }
  // Which item of the device's list the item `index`, which is not About, is.
  std::size_t DeviceIndex(std::uint16_t list, std::size_t index) const noexcept {
    return list == DeviceMenu::kSettings && index > AboutRow() ? index - 1 : index;
  }

  // The lists and the page of controls.
  std::string MenuTitle(std::uint16_t list) const override;
  std::size_t MenuCount(std::uint16_t list) const override;
  ui::MenuItem MenuItemAt(std::uint16_t list, std::size_t index) const override;
  ui::MenuText MenuTextAt(std::uint16_t list, std::size_t index) const override;
  ui::MenuHeading MenuHeadingAt(std::uint16_t list, std::size_t index) const override;
  bool MenuRepeatsHeadings(std::uint16_t list) const override { return list == kAbout || list == LibraryStats::kStats; }
  bool MenuInvertsHeadings(std::uint16_t list) const override { return list == kAbout; }
  bool MenuProse(std::uint16_t list) const override { return license_.Has(list); }
  bool MenuSingleLine(std::uint16_t list) const override {
    return list == LibraryStats::kGoal || DeviceMenu::Has(list);
  }
  std::string_view MenuLeave(std::uint16_t list) const override;
  std::string_view MenuVerb(std::uint16_t list) const override;
  ui::MenuAfter MenuChoose(std::uint16_t list, std::size_t index) override;
  std::string PageTitle(std::uint16_t /*page*/) const override { return std::string(DeviceMenu::kLightTitle); }
  ui::MenuText PageTextAt(std::uint16_t /*page*/, std::size_t row) const override { return device_.LightText(row); }
  void PageDid(std::uint16_t page, const ui::ControlSession::Done& done) override;

  ui::ControlMenu menu_{*this};
  DeviceMenu device_;
  AboutDevice about_;
  LicensePage license_{kLicenses};
  LibraryStats stats_;
  bool choiceMade_ = false;
};

}  // namespace bn::reader
