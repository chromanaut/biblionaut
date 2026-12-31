#include "settings/device_settings.h"

#include <cstdint>

#include "core/light.h"
#include "core/log_line.h"
#include "settings/reader_settings.h"

namespace bn::reader {

void DeviceSettings::ForgetCard() noexcept {
  sleepScreen_ = SleepScreen::kCover;
  light_.reset();
  lightOn_.reset();
  warmth_.reset();
  vibration_.reset();
  chosen_ = false;
}

void DeviceSettings::Restore(const ReaderSettings& settings) noexcept {
  sleepScreen_ = settings.sleepScreen;
  light_ = settings.light;
  lightOn_ = settings.lightOn;
  warmth_ = settings.warmth;
  vibration_ = settings.vibration;
  chosen_ = false;
  SetLightAsKept();
  if (vibration_ && haptics_ != nullptr) {
    haptics_->SetOn(*vibration_);
  }
}

void DeviceSettings::Collect(ReaderSettings& settings) const noexcept {
  settings.sleepScreen = sleepScreen_;
  settings.light = light_;
  settings.lightOn = lightOn_;
  settings.warmth = warmth_;
  settings.vibration = vibration_;
}

void DeviceSettings::ChooseSleepScreen(SleepScreen screen) noexcept {
  chosen_ = true;
  if (screen != sleepScreen_) {
    sleepScreen_ = screen;
    core::LogLine line;
    line.Text("book: sleep screen chosen: ").Text(SleepScreenName(screen));
    stream_.SendText(line.View());
  }
}

void DeviceSettings::ChooseVibration(bool on) noexcept {
  if (haptics_ != nullptr) {
    haptics_->SetOn(on);
  }
  vibration_ = on;
  chosen_ = true;
  stream_.SendText(on ? "book: vibration chosen: on" : "book: vibration chosen: off");
}

void DeviceSettings::SetLightAsKept() noexcept {
  if (frontLight_ == nullptr) {
    return;
  }
  // The warmth first, so that the light comes on at the warmth kept.
  if (warmth_ && frontLight_->HasWarmth()) {
    frontLight_->SetWarmth(*warmth_);
  }
  const std::uint16_t level = light_ ? core::LightAt(*light_) : std::uint16_t{0};
  if (lightOn_ && !*lightOn_) {
    // The reader left the light switched off: it stays off, or goes off
    // where the device starts it on, and comes on again at the level kept.
    if (frontLight_->Level() != 0) {
      frontLight_->Set(0);
    }
    frontLight_->SetToggleLevel(level);
  } else if (light_) {
    frontLight_->Set(level);
  }
}

std::uint8_t DeviceSettings::LightPosition(std::uint16_t level) const noexcept {
  // Several dim positions give the same current.
  return light_ && core::LightAt(*light_) == level ? *light_ : core::LightPosition(level);
}

void DeviceSettings::ToggleLight() noexcept {
  if (frontLight_ != nullptr) {
    const bool wasOn = Level() != 0;
    const std::uint16_t level = frontLight_->Toggle();
    if ((level != 0) != wasOn) {
      LightSwitched(level);
    }
  }
}

void DeviceSettings::LightSwitched(std::uint16_t level) noexcept {
  // A shortcut alone cannot authorize replacing unreadable settings.
  lightOn_ = level != 0;
  if (level != 0) {
    light_ = LightPosition(level);
  }
}

std::uint16_t DeviceSettings::PreviewLight(std::uint8_t position) noexcept {
  const auto level = core::LightAt(position);
  if (frontLight_ != nullptr) {
    frontLight_->Set(level);
  }
  return level;
}

void DeviceSettings::PreviewWarmth(std::uint8_t warmth) noexcept {
  if (HasWarmth()) {
    frontLight_->SetWarmth(warmth);
  }
}

void DeviceSettings::ChooseLight(std::uint8_t position) noexcept {
  light_ = position;
  if (lightOn_) {
    lightOn_ = position != 0;
  }
  chosen_ = true;
}

void DeviceSettings::ChooseWarmth(std::uint8_t warmth) noexcept {
  warmth_ = warmth;
  chosen_ = true;
}

}  // namespace bn::reader
