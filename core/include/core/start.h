#pragma once

#include <cstddef>
#include <cstdint>

// Why the device started: what ended the previous run, as far as its
// hardware reports. The diagnostic stream sends the cause at its start, so
// that a run that something other than its owner cut short (the supply
// falling too low, a watchdog) is not mistaken for a fresh start.

namespace bn::core {

// The numbers are sent in the stream: add at the end, and never renumber.
enum class StartCause : std::uint8_t {
  kUnknown = 0,  // The hardware does not report a cause, or reports one that has no name here.
  kPowerOn,      // Power came on.
  kResetPin,     // The reset pin was pulled: on a device with a reset button, the button.
  kHost,         // A computer on the USB port requested it, as it does when firmware is flashed.
  kSoftware,     // The firmware restarted itself.
  kCrash,        // A fault or an abort ended the run before. core/crash.h has what is kept of it.
  kWatchdog,     // A watchdog found that the previous run had stopped turning, or was stuck.
  kBrownout,     // The supply fell too low to go on.
  kDeepSleep,    // It woke from deep sleep.
};
inline constexpr std::size_t kStartCauses = 9;

// "unknown", "power on", "the reset pin", ... ; "unknown" for a number
// that is none of them.
const char* StartCauseName(StartCause cause) noexcept;

}  // namespace bn::core
