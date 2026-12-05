#pragma once

#include <cstddef>
#include <cstdint>

// The device's power: what its battery holds, whether it is also fed from
// outside, how it spends the time in which it has nothing to do, putting it
// to sleep, and switching it off.
//
// Three things here are called sleep or the like, and they are not one:
//
// - Light sleep (PowerMode::kLightSleep) is a way of spending idle time.
//   The device goes into it and comes out of it by itself, many times a
//   second, with everything in memory as it was.
// - Sleep() is what the Power button asks for. Asleep, a device draws as
//   little as it can, and its panel keeps the last picture it was given.
//   Its Power button wakes it, and waking is a new start: nothing is kept
//   of what was in memory but what a crash store keeps (core/crash.h), and
//   the start is told as StartCause::kDeepSleep.
// - SwitchOff() lets go of the battery, for when it has too little left.
//
// What it takes for a device to sleep, which of its pins can wake it, and
// what has to be switched off first, are its own: a port that has not
// worked them out says that its device cannot sleep, and it stays awake.

namespace bn::core {

// How the device spends the time in which it has nothing to do.
enum class PowerMode : std::uint8_t {
  kAwake = 0,       // Awake and at full speed, waiting.
  kLightSleep = 1,  // Asleep, and woken for each turn of the application's loop and by the Power button.
  kLowClock = 2,    // Awake, with its clock lowered.
};
inline constexpr std::size_t kPowerModes = 3;

// "awake", "light" and "clock"; "awake" for a number that is none of them.
const char* PowerModeName(PowerMode mode) noexcept;

// The battery's voltage, from a number of readings taken one after another.
struct BatteryReading {
  bool ok = false;               // False if it could not be read at all: the rest is then 0.
  bool calibrated = false;       // The device's own calibration was applied.
  std::uint16_t millivolts = 0;  // The mean of the readings,
  std::uint16_t least = 0;       // the least of them,
  std::uint16_t most = 0;        // and the most.
};

// What a battery gauge measures of the current through the battery, on a
// device that has one: a chip of its own that measures the battery, not the
// processor. It says what it last measured, which may be a second old.
struct BatteryCurrent {
  bool ok = false;                 // False with no gauge, or one that could not be read: the rest is then 0.
  std::int16_t milliamps = 0;      // Positive while the battery is charged, negative while it is drawn on.
  std::uint16_t remainingMah = 0;  // The charge the gauge counts as left in the battery.
};

// The light sleeping the device has done since it started.
struct SleepStats {
  std::uint64_t asleepUs = 0;  // All the time spent asleep.
  std::uint32_t sleeps = 0;    // How many times it went to sleep.
};

// Implemented by each hardware port. Not for use from two tasks at once.
class Power {
 public:
  // Gets ready to be asked about the battery and the idle time. Returns
  // false if the port has nothing to offer: every reading is then "not ok".
  [[nodiscard]] virtual bool Start() noexcept = 0;

  // How the device is to spend idle time from now on. Returns false, with
  // nothing changed, if this build of the port cannot do it: the device is
  // then awake when idle, as it is before the first call.
  [[nodiscard]] virtual bool SetMode(PowerMode mode) noexcept = 0;

  // Reads the battery's voltage. The device is awake and at full speed
  // for it whatever the mode, so that one reading can be set beside
  // another. Takes some milliseconds.
  [[nodiscard]] virtual BatteryReading Battery() noexcept = 0;

  // What the battery's gauge measures of the current through it; "not ok"
  // on a device without one. Quick enough to ask once a second whatever
  // the mode: the gauge is asked what it measured, and the processor
  // measures nothing itself.
  [[nodiscard]] virtual BatteryCurrent Current() noexcept = 0;

  // Whether the device is fed from outside, by its USB port: its battery
  // is then being charged, not drawn on.
  [[nodiscard]] virtual bool ExternalPower() noexcept = 0;

  // The light sleeping done so far (PowerMode::kLightSleep).
  [[nodiscard]] virtual SleepStats Sleeping() noexcept = 0;

  // Whether the device can be put to sleep, to be woken by its Power button.
  virtual bool CanSleep() noexcept = 0;

  // Puts the device to sleep. The caller makes it ready first: the panel at
  // rest, its voltages off and its controller asleep (Display::Sleep()), and
  // whatever is to leave the device sent. A device that sleeps does not come
  // back from this. Where it does come back (on the desktop), the device is
  // asleep from then on and its run is over: the caller is to do nothing
  // more. Does nothing if CanSleep() says no.
  virtual void Sleep() noexcept = 0;

  // Switches the device off. On a device running from its battery this
  // does not return, and nothing runs again until its Power button is
  // pressed, which is a start from nothing. Close files first.
  virtual void SwitchOff() noexcept = 0;

 protected:
  ~Power() = default;  // Never destroyed through the interface.
};

}  // namespace bn::core
