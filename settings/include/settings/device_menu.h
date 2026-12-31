#pragma once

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

// The device's settings (settings/device_settings.h) as a screen's menu offers
// them:
//
//   Sleep screen      the book's cover, a band over the page, a plain page
//   Light             on a device with a front light: a page with a slider for
//                     its brightness, and one for its warmth where the light has
//                     two colors
//   Turn light on     on such a device: switches the light, on or off
//   Vibration         on a device with a vibration motor: on, off
//   Date and time     on a device with a clock: the local time to set
//
// It says what the rows, the lists under them and the light's page hold, and
// what choosing does, so that every screen that offers these settings names them
// alike and sets them in the same way. The screen has the menu itself. From its
// own MenuSource, it passes on each question about a list that is one of these
// (Has()). It may show the rows of kSettings as a list, or among its own rows.
//
// The light's page opens in the screen's page of controls. The screen passes it
// what a press or an event did there (SetLight()), and calls SyncLight() where a
// key may have switched the light.
class DeviceMenu final {
 public:
  // The lists. Those of the screen itself have smaller numbers.
  enum List : std::uint16_t {
    kSettings = 0x100,  // A row for each setting that the device has.
    kSleepScreens,
    kVibration,
  };
  static constexpr bool Has(std::uint16_t list) noexcept { return list >= kSettings; }
  // The light's page of controls, whose number is likewise larger than those of
  // the screen's own pages; and its title.
  static constexpr std::uint16_t kLightPage = 0x100;
  static constexpr std::string_view kLightTitle = "Light";

  // The settings, the page of controls and the stream outlast it.
  DeviceMenu(DeviceSettings& settings, ui::ControlSession& controls, core::TraceStream& stream) noexcept
      : settings_(settings), controls_(controls), stream_(stream) {}

  // Tell the settings when the menu opens and when it enters a child list.
  void Open() noexcept { clockSet_ = false; }
  void Entered(std::uint16_t list) noexcept;

  // What the lists hold (MenuSource). The screen gives kSettings a title itself.
  // Every row has one line, with what is in force at its right
  // (MenuSource::MenuSingleLine()).
  std::string Title(std::uint16_t list) const;
  std::size_t Count(std::uint16_t list) const noexcept;
  ui::MenuItem ItemAt(std::uint16_t list, std::size_t index) const noexcept;
  ui::MenuText TextAt(std::uint16_t list, std::size_t index) const;
  // Whether kSettings has Date and time, which is then its last row. A screen
  // that shows the settings among its own rows may put that one elsewhere.
  bool HasClock() const noexcept { return Offers(Setting::kClock); }
  // What select does with the mark on the item `mark`, for the hint over its
  // button.
  std::string_view Verb(std::uint16_t list, std::size_t mark) const noexcept;
  // Applies a choice. Light opens its page. Only Set clock writes the time.
  ui::MenuAfter Choose(std::uint16_t list, std::size_t index) noexcept;

  // Whether the page of controls open is the light's; and the text of its rows,
  // and the light's position and warmth, while it is.
  bool LightOpen() const noexcept { return controls_.Shows(kLightPage); }
  ui::MenuText LightText(std::size_t row) const;
  std::uint8_t LightAt() const noexcept { return static_cast<std::uint8_t>(controls_.ValueAt(kBrightnessRow)); }
  std::uint8_t WarmthAt() const noexcept { return static_cast<std::uint8_t>(controls_.ValueAt(kWarmthRow)); }
  // Adds to `line` what the light's page shows.
  void AddLight(core::LogLine& line) const noexcept;
  // Sets the light as its page says after `done`: at once, and for good where
  // the reader has left the control there, which it logs.
  void SetLight(const ui::ControlSession::Done& done) noexcept;

  // Reads the light's level again, which a key may have changed, and moves the
  // slider of its page if that is open. Returns whether what the rows or the
  // page say has changed since. A screen calls it as it opens its menu, and
  // while either is shown.
  bool SyncLight() noexcept;

 private:
  enum class Setting : std::uint8_t { kSleepScreen, kLight, kToggleLight, kVibration, kClock };
  enum LightRow : std::uint8_t { kBrightnessRow, kWarmthRow, kLightRows };
  // The setting at `index` of those that the device has.
  Setting SettingAt(std::size_t index) const noexcept;
  bool Offers(Setting setting) const noexcept;
  void OpenLight() noexcept;

  DeviceSettings& settings_;
  ui::ControlSession& controls_;
  core::TraceStream& stream_;
  ClockMenu clock_;
  bool clockSet_ = false;
  // The light's level, as the rows and the page say it.
  std::uint16_t lightLevel_ = 0;
};

}  // namespace bn::reader
