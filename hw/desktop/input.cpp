#include "core/input.h"

#include <cstdio>
#include <cstdlib>
#include <string>

#include "core/power.h"
#include "desktop/device_profile.h"
#include "desktop/scripted_input.h"
#include "desktop/sim_power.h"
#include "hw/desktop.h"
#include "hw/platform.h"

namespace bn::hw {

bool DesktopInput::Next(core::InputEvent& event) noexcept {
  while (source_.Next(event)) {
    if (!core::IsButton(event.kind) || event.button != core::Button::kPower) {
      return true;
    }
    // A script may still have the hold and the release of the press that woke
    // the device. Ignore them until the next press. The window drops them
    // itself when the device restarts.
    if (event.kind == core::InputEventKind::kPress) {
      waking_ = false;
    }
    if (!waking_ && controls_.key == core::PowerKey::kReadable) {
      return true;
    }
  }
  return false;
}

bool DesktopInput::PollWake() noexcept {
  const auto gesture =
      controls_.wake == core::WakeGesture::kPress ? core::InputEventKind::kPress : core::InputEventKind::kHold;
  core::InputEvent event{};
  while (source_.Next(event)) {
    if (event.kind == gesture && event.button == core::Button::kPower) {
      waking_ = true;
      SystemSimPower().Wake();
      return true;
    }
  }
  return false;
}

const char* DesktopInput::SleepHelp() const noexcept {
  return controls_.key == core::PowerKey::kReadable ? "Hold Power to sleep."
                                                    : "Choose Sleep in the book menu or in Settings.";
}

const char* DesktopInput::WakeHelp() const noexcept {
  return controls_.wake == core::WakeGesture::kPress ? "Press Power to wake the device."
                                                     : "Hold Power to wake the device.";
}

core::Input& SystemInput() noexcept {
  // NOLINTNEXTLINE(concurrency-mt-unsafe): read once, before any other thread exists.
  const char* script = std::getenv("BN_INPUT");
  static ScriptedInput instance(SystemClock(), script != nullptr ? script : "", ChosenDevice().touch);
  static bool reported = false;
  if (!reported) {
    reported = true;
    for (const std::string& problem : instance.Problems()) {
      std::fprintf(stderr, "warning: cannot parse BN_INPUT entry '%s', so the desktop ignores it\n", problem.c_str());
    }
  }
  return instance;
}

}  // namespace bn::hw
