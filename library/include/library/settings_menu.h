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

// The menus of the Settings and Stats tabs, which SettingsScreen and the
// desktop's preview show. docs/screens.md (The settings beside the library)
// describes them.
//
// Settings has the device's settings (settings/device_menu.h) and About
// (settings/about.h), from which the reader can open license texts
// (settings/license_page.h). Stats has the rows of LibraryStats.
//
// A setting applies immediately, and the menu stays open. The menu closes if
// the reader presses Back, chooses another tab, or selects a row of the Stats
// tab that opens no list.
class SettingsMenu final : private ui::ControlMenuSource {
 public:
  // `settings`, `stream`, and everything that `about` points to must outlast
  // this object.
  SettingsMenu(DeviceSettings& settings, const AboutDevice& about, core::TraceStream& stream) noexcept
      : device_(settings, menu_.Page(), stream), about_(about) {}

  // Opens the menu of `tab` at its first row. `hints` is whether the device has
  // a row of buttons. The Stats tab shows `stats`.
  void Open(bool hints, LibraryTab tab = LibraryTab::kSettings, LibraryStats stats = {}) noexcept;
  // Returns the menu, for its state. To draw it or to pass it input, call
  // Draw(), Take(), or TakeEvent() of this class instead.
  ui::ControlMenu& Shown() noexcept { return menu_; }
  const ui::ControlMenu& Shown() const noexcept { return menu_; }

  // These act on a press from the queue, or on an event immediately, as
  // ui::ControlMenu does. Take() also returns kMoved if a touch only hid the
  // mark.
  ui::Menu::Result Take(const ui::ScreenPress& press) noexcept;
  void TakeEvent(const core::InputEvent& event) noexcept;
  // Draws the open list or page of controls, `margin` pixels from each edge.
  // Returns whether it is another one than before (ui::ControlMenu::Draw()).
  [[nodiscard]] bool Draw(ui::MenuDrawer& drawer, ui::GlyphPanel& panel, std::uint16_t margin) noexcept;
  // Adds a description of the drawing to `line`, for the log.
  void AddShown(core::LogLine& line) const noexcept;
  // Updates the menu if the light's key has switched the light. Call this in
  // each turn.
  void SyncLight() noexcept;
  // Returns whether the reader has chosen a device setting since ChoiceSaved(),
  // so the settings may have to be saved. Opening the light's page counts too.
  // The Stats tab saves its own changes.
  bool ChoiceMade() const noexcept { return choiceMade_; }
  void ChoiceSaved() noexcept { choiceMade_ = false; }

 private:
  // The numbers of About and of the first license text (LicensePage).
  // DeviceMenu and LibraryStats number the other lists.
  static constexpr std::uint16_t kAbout = 0;
  static constexpr std::uint16_t kLicenses = 0x40;
  static_assert(!LibraryStats::Has(kAbout) && LibraryStats::kResetAll < kLicenses && kLicenses < DeviceMenu::kSettings);
  // Returns the row of About, which comes before Sleep and Date and time, and
  // after the other settings of the device.
  std::size_t AboutRow() const noexcept { return device_.Count(DeviceMenu::kSettings) - device_.EndRows(); }
  bool IsAbout(std::uint16_t list, std::size_t index) const noexcept {
    return list == DeviceMenu::kSettings && index == AboutRow();
  }
  // Converts the row `index`, which must not be About, to its index in
  // DeviceMenu.
  std::size_t DeviceIndex(std::uint16_t list, std::size_t index) const noexcept {
    return list == DeviceMenu::kSettings && index > AboutRow() ? index - 1 : index;
  }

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
  ui::MenuAfter MenuToggle(std::uint16_t list, std::size_t index) override;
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
