#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

// The device's power: how much charge its battery holds, whether it also has
// external power, how it spends idle time, putting it to sleep, and
// switching it off.
//
// Three different things here are called sleep or something similar:
//
// - Light sleep (PowerMode::kLightSleep) is a way of spending idle time.
//   The device enters and leaves it by itself, many times a second, and
//   everything in memory stays as it was.
// - Sleep() is what the Power button requests, and what the application does
//   by itself once nobody has used the device for a while. While asleep, a
//   device draws as little power as it can, and its panel keeps the last
//   picture it was given. Its Power button wakes it, and waking is a fresh start.
//   Nothing in memory survives except what a crash store keeps (core/crash.h), and
//   the start is reported as StartCause::kDeepSleep.
// - SwitchOff() disconnects the device from its battery, for when the
//   battery has too little charge left.
//
// What a device needs in order to sleep, which of its pins can wake it, and
// what must be switched off first are specific to each device. A port that
// has not worked them out reports that its device cannot sleep, and the
// device stays awake.

namespace bn::core {

// How the device spends the time in which it has nothing to do.
enum class PowerMode : std::uint8_t {
  kAwake = 0,       // Awake and at full speed, waiting.
  kLightSleep = 1,  // Asleep, and woken for each turn of the application's loop and by the Power button.
  kLowClock = 2,    // Awake, with its clock lowered.
};
inline constexpr std::size_t kPowerModes = 3;

// Returns "awake", "light" or "clock"; "awake" for a value that is none of
// them.
const char* PowerModeName(PowerMode mode) noexcept;

// The battery's voltage, from several readings taken one after another.
struct BatteryReading {
  bool ok = false;               // False if it could not be read at all: the rest is then 0.
  bool calibrated = false;       // The device's own calibration was applied.
  std::uint16_t millivolts = 0;  // The mean of the readings,
  std::uint16_t least = 0;       // the least of them,
  std::uint16_t most = 0;        // and the most.
};

// The current through the battery and the charge in it, as measured by a
// battery gauge on a device that has one. The gauge is a separate chip that
// measures the battery; the processor does not measure it. The gauge
// reports its last measurement, which may be a second old.
struct BatteryCurrent {
  bool ok = false;                 // False with no gauge, or one that could not be read: the rest is then 0.
  std::int16_t milliamps = 0;      // Positive while the battery is charging, negative while it is discharging.
  std::uint16_t remainingMah = 0;  // The charge the gauge counts as left in the battery.
  std::uint16_t fullMah = 0;       // The charge the gauge counts a full battery as holding.
  std::uint16_t percent = 0;       // remainingMah as a percentage of fullMah, as the gauge reports it.
  // The charge the gauge has counted out of the battery: it rises while
  // the battery discharges and falls while it charges, below zero once more
  // charge has gone in than came out since the gauge last cleared it.
  // Unlike the values above, it depends on none of the gauge's settings for
  // the battery. The gauge holds it in 16 bits, so it wraps from 32,767 to
  // -32,768 and back: compare two readings by their difference modulo
  // 65,536.
  std::int16_t countedOutMah = 0;
};

// What a port knows about its device's battery, for working out the share of
// its charge that is left (reader/battery_level.h). The values come from a
// measured discharge, or, until there has been one, from an estimate; the
// port says which (docs/battery-calibration.md).
struct BatteryModel {
  // The charge the battery gives from full until its voltage reaches
  // millivoltsAtTenths[0].
  std::uint16_t capacityMah = 0;
  // The battery's voltage, under the load of a device that is awake, when
  // 0%, 10%, 20% and so on up to 100% of that charge is left. Each is
  // higher than the one before.
  std::array<std::uint16_t, 11> millivoltsAtTenths{};
};

// The light sleep the device has done since it started.
struct SleepStats {
  std::uint64_t asleepUs = 0;  // All the time spent asleep.
  std::uint32_t sleeps = 0;    // How many times it went to sleep.
};

// The key may belong to a separate power controller. How the device
// wakes is independent of whether the firmware can read the key.
enum class PowerKey : std::uint8_t { kReadable, kWakeOnly };
enum class WakeGesture : std::uint8_t { kHold, kPress };

struct PowerControls {
  PowerKey key = PowerKey::kReadable;
  WakeGesture wake = WakeGesture::kHold;
};

// Implemented by each hardware port. Not for use from two tasks at once.
class Power {
 public:
  // Prepares to answer questions about the battery and idle time. Returns
  // false if the port supports none of it: every reading is then "not ok".
  [[nodiscard]] virtual bool Start() noexcept = 0;

  // Sets how the device spends idle time from now on. Returns false, and
  // changes nothing, if this build of the port does not support the mode:
  // the device is then awake when idle, as it is before the first call.
  [[nodiscard]] virtual bool SetMode(PowerMode mode) noexcept = 0;

  // Reads the battery's voltage. The device stays awake and at full speed
  // during the reading, whatever the mode, so that readings can be compared
  // with one another. Takes several milliseconds.
  [[nodiscard]] virtual BatteryReading Battery() noexcept = 0;

  // The current through the battery, as its gauge measures it; "not ok" on
  // a device without a gauge. Fast enough to call once a second in any
  // mode: the call reads the gauge's last measurement, and the processor
  // measures nothing itself.
  [[nodiscard]] virtual BatteryCurrent Current() noexcept = 0;

  // Whether the device has external power from its USB port. Its battery
  // is then charging, not discharging.
  [[nodiscard]] virtual bool ExternalPower() noexcept = 0;

  // Check for USB power again before automatic sleep or a low-battery
  // shutdown. Return true only for a fresh reading that shows no USB power.
  [[nodiscard]] virtual bool ConfirmOnBattery() noexcept { return false; }

  // Whether the charge has finished, so that the battery is full. The
  // charger reports it, or the port works it out where its charger does not
  // (hw/charge_end.h). False without external power, and on a device whose
  // port can tell neither way.
  [[nodiscard]] virtual bool ChargeDone() noexcept = 0;

  // What the port knows about the device's battery; null if it knows
  // nothing. It needs no Start().
  [[nodiscard]] virtual const BatteryModel* Model() noexcept = 0;

  // The percentage of the battery's charge that is left, from a gauge that
  // was given a profile of this battery and works the percentage out by
  // itself. Nothing on a device without such a gauge, and when it could not
  // be read. BatteryCurrent::percent is not such a percentage: it depends on
  // a capacity that a board's maker may never have set.
  [[nodiscard]] virtual std::optional<std::uint8_t> GaugePercent() noexcept { return std::nullopt; }

  // The battery's voltage, in millivolts, under which the application
  // switches the device off by itself (reader/app.h); 0 where it does not.
  // It needs no Start(). Only a port whose SwitchOff() works, or whose
  // device can sleep, returns a voltage: the application stops either way.
  [[nodiscard]] virtual std::uint16_t SwitchOffUnderMv() noexcept = 0;

  // The light sleep done so far (PowerMode::kLightSleep).
  [[nodiscard]] virtual SleepStats Sleeping() noexcept = 0;

  // Whether the device can be put to sleep, to be woken by its Power button.
  virtual bool CanSleep() noexcept = 0;

  // The controls that the reader describes in its menu and on the sleep screen.
  [[nodiscard]] virtual PowerControls Controls() const noexcept { return {}; }

  // Whether to fall back to sleep if SwitchOff() returned and the caller
  // can stay stopped. Some ports restart on USB and must check the supply.
  [[nodiscard]] virtual bool CanSleepAfterFailedShutdown() noexcept { return CanSleep(); }

  // Puts the device to sleep. The caller prepares the device first: the
  // panel at rest, with its voltages off and its controller asleep
  // (Display::Sleep()), and any data that must leave the device already
  // sent. On a device that sleeps, this call does not return. Where it does
  // return (on the desktop), the device is asleep from then on and its run
  // is over: the caller must do nothing more. Does nothing if CanSleep()
  // returns false.
  virtual void Sleep() noexcept = 0;

  // Switches the device off. On a device running from its battery this
  // does not return, and nothing runs again until someone presses its Power
  // button, which starts the device from scratch. Close files first. Where
  // it does return, the device is still on.
  virtual void SwitchOff() noexcept = 0;

 protected:
  ~Power() = default;  // Never destroyed through the interface.
};

}  // namespace bn::core
