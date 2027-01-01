#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "core/log_line.h"
#include "core/trace_stream.h"
#include "settings/clock_menu.h"
#include "settings/device_settings.h"
#include "ui/control_session.h"
#include "ui/menu.h"

namespace bn::reader {

// Provides the rows and the lists of the device's settings for the menu of any
// screen, and applies the reader's choices (docs/settings.md, The device's
// settings in a menu):
//
//   Sleep screen      a list of the three sleep screens
//   Light             if the device has a front light: a switch that toggles it,
//                     and a page with a slider for its brightness. If the light
//                     has two colors, the page also has a slider for its warmth
//   Vibration         if the device has a vibration motor: a list of on and off
//   Sleep             if the firmware cannot read the power key: requests sleep
//   Date and time     if the device has a clock: a list to set the local time
//
// The screen has the menu. Its ui::MenuSource forwards each call about a list
// for which Has() is true. The screen can show the rows of kSettings as a list,
// or among its own rows. The light's page opens in the screen's page of
// controls, and the screen passes each change there to SetLight(). The screen
// also calls SyncLight(), because a key can switch the light at any time.
class DeviceMenu final {
 public:
  // The lists. The screen must give its own lists smaller numbers.
  // ClockMenu::List has the lists of Date and time.
  enum List : std::uint16_t {
    kSettings = 0x100,  // A row for each setting that the device has.
    kSleepScreens,
    kVibration,
  };
  static constexpr bool Has(std::uint16_t list) noexcept { return list >= kSettings; }
  // The number and the title of the light's page of controls. The screen must
  // give its own pages smaller numbers.
  static constexpr std::uint16_t kLightPage = 0x100;
  static constexpr std::string_view kLightTitle = "Light";

  // The settings, the page of controls, and the stream must outlast this
  // object.
  DeviceMenu(DeviceSettings& settings, ui::ControlSession& controls, core::TraceStream& stream) noexcept
      : settings_(settings), controls_(controls), stream_(stream) {}

  // Call these when the menu opens, and when the reader enters a list.
  void Open() noexcept { clockSet_ = false; }
  void Entered(std::uint16_t list) noexcept;

  // Return the contents of the lists, for the same functions of MenuSource. The
  // screen must provide the title of kSettings. Every row has a single line,
  // with the current value at its right (MenuSource::MenuSingleLine()).
  std::string Title(std::uint16_t list) const;
  std::size_t Count(std::uint16_t list) const noexcept;
  ui::MenuItem ItemAt(std::uint16_t list, std::size_t index) const noexcept;
  ui::MenuText TextAt(std::uint16_t list, std::size_t index) const;
  // Returns whether kSettings has Sleep.
  bool HasSleep() const noexcept { return Offers(Setting::kSleep); }
  // Returns the number of rows for Sleep and Date and time, which come last in
  // kSettings, in that order. A screen that adds the rows to its own list can
  // put these rows elsewhere, or leave them out.
  std::size_t EndRows() const noexcept { return (HasSleep() ? std::size_t{1} : 0) + (Offers(Setting::kClock) ? 1 : 0); }
  // Returns the hint over the select button while the mark is on item `mark`.
  std::string_view Verb(std::uint16_t list, std::size_t mark) const noexcept;
  // Applies a choice. Light opens its page. Only Set clock writes the time.
  ui::MenuAfter Choose(std::uint16_t list, std::size_t index) noexcept;
  // Toggles the setting of an item that has a switch. Only Light has a switch.
  // For any other item, changes nothing and returns false.
  bool Toggle(std::uint16_t list, std::size_t index) noexcept;

  // Returns whether the light's page is open. The next three functions apply
  // only while it is: they return the text of a row, and the positions of the
  // sliders.
  bool LightOpen() const noexcept { return controls_.Shows(kLightPage); }
  ui::MenuText LightText(std::size_t row) const;
  std::uint8_t LightAt() const noexcept { return static_cast<std::uint8_t>(controls_.ValueAt(kBrightnessRow)); }
  std::uint8_t WarmthAt() const noexcept { return static_cast<std::uint8_t>(controls_.ValueAt(kWarmthRow)); }
  // Adds the values on the light's page to `line`, for the log.
  void AddLight(core::LogLine& line) const noexcept;
  // Applies `done`, a change on the light's page, to the light. If the change
  // is settled, also keeps it in the settings, and logs it.
  void SetLight(const ui::ControlSession::Done& done) noexcept;

  // Reads the light's level, which a key may have changed, and moves the slider
  // if the light's page is open. Returns whether the screen must draw the rows
  // or the page again. Call this when the menu opens, and while it shows
  // either.
  bool SyncLight() noexcept;

 private:
  enum class Setting : std::uint8_t { kSleepScreen, kLight, kVibration, kSleep, kClock };
  // The settings in the order of their rows. A device may lack some of them.
  static constexpr std::array kInOrder = {Setting::kSleepScreen, Setting::kLight, Setting::kVibration, Setting::kSleep,
                                          Setting::kClock};
  enum LightRow : std::uint8_t { kBrightnessRow, kWarmthRow, kLightRows };
  // Counts only the settings that the device has.
  Setting SettingAt(std::size_t index) const noexcept;
  bool Offers(Setting setting) const noexcept;
  void OpenLight() noexcept;

  DeviceSettings& settings_;
  ui::ControlSession& controls_;
  core::TraceStream& stream_;
  ClockMenu clock_;
  bool clockSet_ = false;         // Whether the reader has set the clock since the menu opened.
  std::uint16_t lightLevel_ = 0;  // The light's level that the rows and the page show.
};

}  // namespace bn::reader
