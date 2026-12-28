#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "core/input.h"
#include "core/trace_stream.h"
#include "reader/device_menu.h"
#include "reader/device_settings.h"
#include "ui/control_menu.h"
#include "ui/control_session.h"
#include "ui/menu.h"
#include "ui/screen_input.h"

namespace bn::reader {

// The menu of the settings' tab beside the library: the device's settings
// (reader/device_menu.h), with the tabs over the first list. The settings' screen
// (reader/settings_screen.h) shows it, and so does the desktop's preview.
//
// A setting applies at once. The menu stays open whatever the reader chooses:
// only Back, or a tab, leaves it.
class SettingsMenu final : private ui::ControlMenuSource {
 public:
  // Both outlast it.
  SettingsMenu(DeviceSettings& settings, core::TraceStream& stream) noexcept
      : device_(settings, menu_.Page(), stream) {}

  // Opens the menu at its first row. `touch` is whether the reader last used the
  // screen, and not a button, and `hints` whether the device has a row of buttons.
  void Open(bool touch, bool hints) noexcept;
  // The menu, to draw it and to ask what it shows. Presses and events go to Take()
  // and TakeEvent() instead.
  ui::ControlMenu& Shown() noexcept { return menu_; }
  const ui::ControlMenu& Shown() const noexcept { return menu_; }

  // Acts on a press that waited for the panel, or on an event as it comes, as
  // ui::ControlMenu does. Take() returns kMoved also where a touch only took the
  // mark away.
  ui::Menu::Result Take(const ui::ScreenPress& press) noexcept;
  void TakeEvent(const core::InputEvent& event) noexcept;
  // Records a change if a key has switched the light since the menu last said
  // where it is. Call at each turn.
  void SyncLight() noexcept;
  // Whether the reader has chosen anything here since ChoiceSaved(). Opening the
  // light's page counts too, for what the reader may do there.
  bool ChoiceMade() const noexcept { return choiceMade_; }
  void ChoiceSaved() noexcept { choiceMade_ = false; }

 private:
  // The lists and the page of controls, which are all the device's.
  std::string MenuTitle(std::uint16_t list) const override;
  std::size_t MenuCount(std::uint16_t list) const override { return device_.Count(list); }
  ui::MenuItem MenuItemAt(std::uint16_t list, std::size_t index) const override { return device_.ItemAt(list, index); }
  ui::MenuText MenuTextAt(std::uint16_t list, std::size_t index) const override { return device_.TextAt(list, index); }
  bool MenuSingleLine(std::uint16_t list) const override { return DeviceMenu::SingleLine(list); }
  std::string_view MenuLeave(std::uint16_t list) const override;
  std::string_view MenuVerb(std::uint16_t list) const override {
    return device_.Verb(list, menu_.Lists().TheMenu().Mark());
  }
  ui::MenuAfter MenuChoose(std::uint16_t list, std::size_t index) override;
  std::string PageTitle(std::uint16_t /*page*/) const override { return std::string(DeviceMenu::kLightTitle); }
  ui::MenuText PageTextAt(std::uint16_t /*page*/, std::size_t row) const override { return device_.LightText(row); }
  void PageDid(std::uint16_t page, const ui::ControlSession::Done& done) override;

  ui::ControlMenu menu_{*this};
  DeviceMenu device_;
  bool choiceMade_ = false;
};

}  // namespace bn::reader
