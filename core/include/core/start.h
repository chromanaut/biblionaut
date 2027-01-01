#pragma once

#include <cstddef>
#include <cstdint>

// The cause of the device's start, as far as the hardware reports it. The
// diagnostic stream begins with this cause, which shows whether the previous
// run ended normally, or a crash, a watchdog, or a low supply voltage cut it
// short.

namespace bn::core {

// The stream carries these numbers: add new ones at the end, and never
// renumber.
enum class StartCause : std::uint8_t {
  kUnknown = 0,  // The hardware reports no cause, or a cause that has no name here.
  kPowerOn,      // Power came on.
  kResetPin,     // The reset pin. On some devices, a reset button pulls it.
  kHost,         // A computer on the USB port reset the device, for example to flash it.
  kSoftware,     // The firmware restarted itself.
  kCrash,        // A fault or an abort ended the previous run (core/crash.h).
  kWatchdog,     // A watchdog found that the previous run was stuck.
  kBrownout,     // The supply voltage fell too low.
  kDeepSleep,    // The device woke from deep sleep.
};
inline constexpr std::size_t kStartCauses = 9;

// Returns whether the previous run ended in order, with a complete picture on
// the panel: the device slept or was switched off, or the firmware restarted
// it. A device that sleeps by cutting its own power, such as the X4 on its
// battery, reports kPowerOn when it wakes. Any other cause can end a run during
// a refresh.
constexpr bool EndedInOrder(StartCause cause) noexcept {
  switch (cause) {
    case StartCause::kPowerOn:
    case StartCause::kSoftware:
    case StartCause::kDeepSleep:
      return true;
    case StartCause::kUnknown:
    case StartCause::kResetPin:
    case StartCause::kHost:
    case StartCause::kCrash:
    case StartCause::kWatchdog:
    case StartCause::kBrownout:
      break;
  }
  return false;
}

// Returns the cause in words, such as "power on" or "the reset pin", and
// "unknown" for an unknown number.
const char* StartCauseName(StartCause cause) noexcept;

}  // namespace bn::core
