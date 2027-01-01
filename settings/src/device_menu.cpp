#include "settings/device_menu.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

#include "core/light.h"
#include "core/log_line.h"
#include "settings/clock_menu.h"
#include "settings/device_settings.h"
#include "settings/reader_settings.h"
#include "ui/control_session.h"
#include "ui/controls.h"
#include "ui/menu.h"

namespace bn::reader {

namespace {

// The sleep screens and their labels, in the order of the list.
constexpr std::array<SleepScreen, 3> kScreens = {SleepScreen::kCover, SleepScreen::kBand, SleepScreen::kPlain};

const char* ScreenLabel(SleepScreen screen) noexcept {
  switch (screen) {
    case SleepScreen::kCover:
      return "The book's cover";
    case SleepScreen::kBand:
      return "A band over the page";
    case SleepScreen::kPlain:
      return "A plain page";
  }
  return "";
}

// The choices for the vibration, in the order of the list.
constexpr std::array<const char*, 2> kVibrationLabels = {"On", "Off"};

const char* VibrationLabel(bool on) noexcept { return on ? kVibrationLabels[0] : kVibrationLabels[1]; }

// The change of either slider at a press of a button.
constexpr std::uint16_t kLightStep = 5;

}  // namespace

bool DeviceMenu::Offers(Setting setting) const noexcept {
  switch (setting) {
    case Setting::kSleepScreen:
      return true;
    case Setting::kLight:
      return settings_.HasLight();
    case Setting::kVibration:
      return settings_.HasVibration();
    case Setting::kSleep:
      return settings_.OffersSleep();
    case Setting::kClock:
      return settings_.Clock() != nullptr;
  }
  return false;
}

DeviceMenu::Setting DeviceMenu::SettingAt(std::size_t index) const noexcept {
  for (const Setting setting : kInOrder) {
    if (!Offers(setting)) {
      continue;
    }
    if (index == 0) {
      return setting;
    }
    --index;
  }
  return Setting::kSleepScreen;
}

void DeviceMenu::Entered(std::uint16_t list) noexcept {
  if (list == ClockMenu::kSetup && settings_.Clock() != nullptr) {
    clockSet_ = false;
    clock_.Open(*settings_.Clock());
  }
}

std::string DeviceMenu::Title(std::uint16_t list) const {
  if (ClockMenu::Has(list)) {
    return ClockMenu::Title(list);
  }
  switch (list) {
    case kSleepScreens:
      return "Sleep screen";
    case kVibration:
      return "Vibration";
    default:
      break;
  }
  return {};
}

std::size_t DeviceMenu::Count(std::uint16_t list) const noexcept {
  if (ClockMenu::Has(list)) {
    return settings_.Clock() == nullptr ? 0 : clock_.Count(list);
  }
  switch (list) {
    case kSettings:
      return static_cast<std::size_t>(
          std::ranges::count_if(kInOrder, [this](Setting setting) { return Offers(setting); }));
    case kSleepScreens:
      return kScreens.size();
    case kVibration:
      return kVibrationLabels.size();
    default:
      break;
  }
  return 0;
}

ui::MenuItem DeviceMenu::ItemAt(std::uint16_t list, std::size_t index) const noexcept {
  if (ClockMenu::Has(list)) {
    return clock_.ItemAt(list, index);
  }
  switch (list) {
    case kSettings:
      switch (SettingAt(index)) {
        case Setting::kSleepScreen:
          return {.kind = ui::MenuItem::Kind::kList, .list = kSleepScreens};
        case Setting::kLight:
        case Setting::kSleep:
          return {.kind = ui::MenuItem::Kind::kAction};
        case Setting::kVibration:
          return {.kind = ui::MenuItem::Kind::kList, .list = kVibration};
        case Setting::kClock:
          return {.kind = ui::MenuItem::Kind::kList, .list = ClockMenu::kSetup};
      }
      break;
    case kSleepScreens:
      return {.kind = ui::MenuItem::Kind::kOption,
              .current = index < kScreens.size() && kScreens[index] == settings_.SleepScreenChosen()};
    case kVibration:
      return {.kind = ui::MenuItem::Kind::kOption,
              .current =
                  settings_.HasVibration() && index < kVibrationLabels.size() && (index == 0) == settings_.Vibration()};
    default:
      break;
  }
  return {};
}

ui::MenuText DeviceMenu::TextAt(std::uint16_t list, std::size_t index) const {
  if (ClockMenu::Has(list)) {
    return clock_.TextAt(list, index);
  }
  switch (list) {
    case kSettings:
      switch (SettingAt(index)) {
        case Setting::kSleepScreen:
          return {.label = "Sleep screen", .value = ScreenLabel(settings_.SleepScreenChosen()), .opens = true};
        case Setting::kLight:
          // Leave out the brightness while the light is off, because the switch
          // already shows that state.
          return {.label = std::string(kLightTitle),
                  .value = lightLevel_ == 0 ? "" : std::to_string(settings_.LightPosition(lightLevel_)),
                  .opens = true,
                  .switchOn = lightLevel_ != 0};
        case Setting::kVibration:
          return {.label = "Vibration", .value = VibrationLabel(settings_.Vibration()), .opens = true};
        case Setting::kSleep:
          return {.label = "Sleep", .value = "On battery only"};
        case Setting::kClock:
          return {.label = ClockMenu::Title(ClockMenu::kSetup), .value = clockSet_ ? "Clock set" : "", .opens = true};
      }
      break;
    case kSleepScreens:
      return {.label = index < kScreens.size() ? ScreenLabel(kScreens[index]) : ""};
    case kVibration:
      return {.label = index < kVibrationLabels.size() ? kVibrationLabels[index] : ""};
    default:
      break;
  }
  return {};
}

std::string_view DeviceMenu::Verb(std::uint16_t list, std::size_t mark) const noexcept {
  if (list == ClockMenu::kSetup && mark == ClockMenu::kSave) {
    // Set clock is only text while the clock cannot accept the date.
    return ItemAt(list, mark).kind == ui::MenuItem::Kind::kText ? "" : "Set";
  }
  return list == kSettings || list == ClockMenu::kSetup ? "Open" : "Choose";
}

ui::MenuAfter DeviceMenu::Choose(std::uint16_t list, std::size_t index) noexcept {
  if (ClockMenu::Has(list) && settings_.Clock() != nullptr) {
    const auto after = clock_.Choose(*settings_.Clock(), list, index);
    if (list == ClockMenu::kSetup) {
      clockSet_ = after == ui::MenuAfter::kUp;
      if (clockSet_) {
        settings_.ClockSet(clock_.Draft());
      }
      stream_.SendText(clockSet_ ? "book: clock set" : "book: could not set the clock");
    }
    return after;
  }
  // An index past the end of a list chooses the current value again.
  switch (list) {
    case kSettings:
      switch (SettingAt(index)) {
        case Setting::kLight:
          OpenLight();
          return ui::MenuAfter::kStay;
        case Setting::kSleep:
          settings_.RequestSleep();
          return ui::MenuAfter::kClose;
        case Setting::kSleepScreen:
        case Setting::kVibration:
        case Setting::kClock:
          break;  // Each opens its list.
      }
      break;
    case kSleepScreens:
      settings_.ChooseSleepScreen(index < kScreens.size() ? kScreens[index] : settings_.SleepScreenChosen());
      return ui::MenuAfter::kUp;
    case kVibration:
      if (settings_.HasVibration()) {
        settings_.ChooseVibration(index < kVibrationLabels.size() ? index == 0 : settings_.Vibration());
      }
      return ui::MenuAfter::kUp;
    default:
      break;
  }
  return ui::MenuAfter::kStay;
}

bool DeviceMenu::Toggle(std::uint16_t list, std::size_t index) noexcept {
  if (list != kSettings || SettingAt(index) != Setting::kLight) {
    return false;
  }
  settings_.ToggleLight();
  static_cast<void>(SyncLight());
  return true;
}

void DeviceMenu::OpenLight() noexcept {
  // Use the level, not the saved position, because a key may have switched the
  // light off.
  lightLevel_ = settings_.Level();
  const std::array<ui::Control, kLightRows> controls = {
      ui::Control{.value = settings_.LightPosition(lightLevel_), .most = core::kLightMost, .step = kLightStep},
      ui::Control{.value = settings_.Warmth(), .most = core::kWarmthMost, .step = kLightStep}};
  controls_.Open(kLightPage, std::span(controls).first(settings_.HasWarmth() ? controls.size() : 1));
}

ui::MenuText DeviceMenu::LightText(std::size_t row) const {
  return {.label = row == kWarmthRow ? "Warmth" : "Brightness", .value = std::to_string(controls_.ValueAt(row))};
}

void DeviceMenu::AddLight(core::LogLine& line) const noexcept {
  line.Text(kLightTitle).Text(", at ").Number(LightAt());
  if (controls_.Controls().size() == kLightRows) {
    line.Text(", warmth ").Number(WarmthAt());
  }
}

void DeviceMenu::SetLight(const ui::ControlSession::Done& done) noexcept {
  const bool warmth = done.row == kWarmthRow;
  const std::uint8_t value = warmth ? WarmthAt() : LightAt();
  if (done.result == ui::ControlPage::Result::kChanged && settings_.HasLight()) {
    if (warmth) {
      settings_.PreviewWarmth(value);
    } else {
      lightLevel_ = settings_.PreviewLight(value);
    }
  }
  if (!done.settled) {
    return;
  }
  // This is a choice, so it may replace settings that the session could not
  // read.
  if (warmth) {
    settings_.ChooseWarmth(value);
  } else {
    settings_.ChooseLight(value);
  }
  core::LogLine line;
  line.Text(warmth ? "book: warmth set to " : "book: light set to ")
      .Number(value)
      .Text(done.byFinger ? " by a finger" : " by a button");
  stream_.SendText(line.View());
}

bool DeviceMenu::SyncLight() noexcept {
  const std::uint16_t level = settings_.Level();
  if (level == lightLevel_) {
    return false;
  }
  lightLevel_ = level;
  if (LightOpen()) {
    controls_.Controls()[kBrightnessRow].value = settings_.LightPosition(level);
  }
  return true;
}

}  // namespace bn::reader
