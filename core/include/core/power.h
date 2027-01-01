#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

// The device's power: its battery, external power, idle time, sleep, and
// switching off. docs/power.md explains what each device does.
//
// Do not confuse these three:
//
// - Light sleep (PowerMode::kLightSleep) is a way to spend idle time. The
//   device enters and leaves it many times a second, and memory keeps its
//   contents.
// - Sleep() stops the device until someone presses its Power button. The
//   application calls it when the reader requests sleep, or when nobody has
//   used the device for a while. The panel keeps its picture. Waking is a fresh
//   start, and nothing in memory survives except what a port keeps in RTC
//   memory, such as a crash report (core/crash.h).
// - SwitchOff() disconnects the device from its battery, for when the battery
//   has too little charge left.
//
// Until a hardware port can put its device to sleep and wake it, the port
// reports that the device cannot sleep (Power::CanSleep()). The device then
// stays awake.

namespace bn::core {

// How the device spends its idle time.
enum class PowerMode : std::uint8_t {
  kAwake = 0,       // Awake and at full speed, waiting.
  kLightSleep = 1,  // In light sleep. The chip wakes for each turn of the application's loop, and for the Power button.
  kLowClock = 2,    // Awake, with a lower processor clock.
};
inline constexpr std::size_t kPowerModes = 3;

// Returns "awake", "light", or "clock", and "awake" for an unknown value.
const char* PowerModeName(PowerMode mode) noexcept;

// The battery's voltage, from several readings in a row.
struct BatteryReading {
  bool ok = false;               // Whether the port could read it. If not, the rest is 0.
  bool calibrated = false;       // Whether the port applied the device's own calibration.
  std::uint16_t millivolts = 0;  // The mean of the readings.
  std::uint16_t least = 0;       // The lowest reading.
  std::uint16_t most = 0;        // The highest reading.
};

// The battery's current and charge, from a battery gauge, which is a separate
// chip that only some devices have. The gauge returns its last measurement,
// which may be a second old.
struct BatteryCurrent {
  bool ok = false;                 // False if there is no gauge, or if the port could not read it. The rest is then 0.
  std::int16_t milliamps = 0;      // Positive while the battery charges, negative while it discharges.
  std::uint16_t remainingMah = 0;  // The charge left in the battery, as the gauge counts it.
  std::uint16_t fullMah = 0;       // The charge of a full battery, as the gauge counts it.
  std::uint16_t percent = 0;       // remainingMah as a percentage of fullMah, as the gauge reports it.
  // The charge that has left the battery since the gauge last cleared this
  // count. It rises while the battery discharges, and falls while it charges,
  // also below zero. Unlike the values above, it does not depend on the gauge's
  // settings for the battery. The gauge holds it in 16 bits, so it wraps from
  // 32,767 to -32,768 and back. Compare two readings by their difference modulo
  // 65,536.
  std::int16_t countedOutMah = 0;
};

// What a port knows about its battery. BatteryLevel calculates the remaining
// charge from it (settings/battery_level.h). The values come from a measured
// discharge, or are an estimate until somebody has measured one
// (docs/battery-calibration.md).
struct BatteryModel {
  // The charge that the battery supplies from full until its voltage falls to
  // millivoltsAtTenths[0].
  std::uint16_t capacityMah = 0;
  // The battery's voltage when 0%, 10%, 20%, and so on up to 100% of that
  // charge is left, while the device is awake. Each is higher than the previous
  // one.
  std::array<std::uint16_t, 11> millivoltsAtTenths{};
};

// The device's light sleep since its start.
struct SleepStats {
  std::uint64_t asleepUs = 0;  // The total time asleep.
  std::uint32_t sleeps = 0;    // The number of sleeps.
};

// Whether the firmware can read the Power key. With kWakeOnly, only a separate
// power controller can, and it uses the key to wake the device.
enum class PowerKey : std::uint8_t { kReadable, kWakeOnly };
// How the reader wakes the device with the Power key.
enum class WakeGesture : std::uint8_t { kHold, kPress };

struct PowerControls {
  PowerKey key = PowerKey::kReadable;
  WakeGesture wake = WakeGesture::kHold;
};

// The device's power. Each hardware port implements it. Only one task may use
// it at a time.
class Power {
 public:
  // Prepares to read the battery and to set the idle mode. Returns false if the
  // port supports neither. No reading is then `ok`.
  [[nodiscard]] virtual bool Start() noexcept = 0;

  // Sets how the device spends its idle time. Returns false, and changes
  // nothing, if this build of the port does not support the mode. Until the
  // first successful call, the mode is PowerMode::kAwake.
  [[nodiscard]] virtual bool SetMode(PowerMode mode) noexcept = 0;

  // Reads the battery's voltage, which takes several milliseconds. The device
  // stays awake and at full speed meanwhile, in every mode, so that the
  // readings can be compared.
  [[nodiscard]] virtual BatteryReading Battery() noexcept = 0;

  // Returns the gauge's last measurement. It is not `ok` on a device without a
  // gauge. This is fast enough to call once a second in any mode.
  [[nodiscard]] virtual BatteryCurrent Current() noexcept = 0;

  // Returns whether the device has external power from its USB port. The
  // battery is then not discharging.
  [[nodiscard]] virtual bool ExternalPower() noexcept = 0;

  // Reads the supply again before automatic sleep or a shutdown for a low
  // battery. Returns true only if this fresh reading succeeds and shows no USB
  // power.
  [[nodiscard]] virtual bool ConfirmOnBattery() noexcept { return false; }

  // Returns whether the battery has finished charging. The port asks the
  // charger, or infers the end of the charge if the charger does not report it
  // (hw/charge_end.h). Returns false without external power, and on a device
  // whose port supports neither method.
  [[nodiscard]] virtual bool ChargeDone() noexcept = 0;

  // Returns what the port knows about the battery, or null if it knows nothing.
  // You need not call Start() first.
  [[nodiscard]] virtual const BatteryModel* Model() noexcept = 0;

  // Returns the percentage of charge left, from a gauge that has a profile of
  // this battery. Returns nothing on a device without such a gauge, or if the
  // port cannot read it. BatteryCurrent::percent is less reliable, because it
  // depends on a capacity that the board's maker may never have set in the
  // gauge.
  [[nodiscard]] virtual std::optional<std::uint8_t> GaugePercent() noexcept { return std::nullopt; }

  // Returns the battery voltage, in millivolts, below which the application
  // switches the device off (app/app.h), or 0 if it must not. A port returns a
  // voltage only if its SwitchOff() works or its device can sleep, because the
  // application stops in either case. You need not call Start() first.
  [[nodiscard]] virtual std::uint16_t SwitchOffUnderMv() noexcept = 0;

  // Returns the light sleep since the start (PowerMode::kLightSleep).
  [[nodiscard]] virtual SleepStats Sleeping() noexcept = 0;

  // Returns whether Sleep() works: the device can sleep, and its Power button
  // can wake it.
  virtual bool CanSleep() noexcept = 0;

  // Returns which Power controls the device has. The book menu and the sleep
  // screen describe them to the reader.
  [[nodiscard]] virtual PowerControls Controls() const noexcept = 0;

  // Returns whether the caller may call Sleep() after SwitchOff() has returned
  // without switching off. A port whose device restarts if it has USB
  // power must check the supply here.
  [[nodiscard]] virtual bool CanSleepAfterFailedShutdown() noexcept { return CanSleep(); }

  // Puts the device to sleep. Before you call this, switch the panel's voltages
  // off and put its controller to sleep (Display::Sleep()), and send any data
  // that must leave the device. Does nothing if CanSleep() returns false. On a
  // device that can sleep, this does not return. On the desktop it returns, and
  // the caller must then do nothing more, because the run is over.
  virtual void Sleep() noexcept = 0;

  // Switches the device off. Close all files first. If the port can switch its
  // device off, this does not return on battery power, and the device stays off
  // until someone presses its Power button, which starts it afresh. If this
  // returns, the device is still on.
  virtual void SwitchOff() noexcept = 0;

 protected:
  ~Power() = default;  // Never destroyed through the interface.
};

}  // namespace bn::core
