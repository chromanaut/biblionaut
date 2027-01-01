#pragma once

#include <driver/gpio.h>
#include <driver/i2c_master.h>
#include <esp_rom_sys.h>

#include <cstdint>

#include "esp32/bare_i2c_pins.h"
#include "parts/try_again.h"

namespace bn::hw {

// Detects the board by the parts on its I2C bus, and keeps the bus open
// (docs/building.md, Selecting a device). Drivers may use the bus and the
// board's other pins only after a probe has succeeded. Call it first at start,
// from one task, before the drivers start.
class I2cBoard {
 public:
  // Opens the bus, looks for the board's parts, and prepares the board if it
  // finds them. Otherwise it closes the bus and returns null. A probe that
  // fails must have driven only the bus's two pins, because DetectOnce() may
  // call it again.
  using Probe = i2c_master_bus_handle_t (*)() noexcept;

  // The number of times that DetectOnce() repeats a failed probe, and its wait
  // before each. Both values are estimates, not measurements.
  static constexpr int kMoreProbes = 3;
  static constexpr std::uint32_t kProbeAgainUs = 5'000;

  explicit constexpr I2cBoard(Probe probe) noexcept : probe_(probe) {}

  [[nodiscard]] i2c_master_bus_handle_t Bus() const noexcept { return probe_(); }
  [[nodiscard]] bool Found() const noexcept { return Bus() != nullptr; }

  // Probes until a probe succeeds, 1 + kMoreProbes times at most, on the bus
  // with the pins `Data` and `Clock`. One failed transfer fails a probe, even
  // on the right board: a part may still be starting, or may hold the data line
  // low because the last run ended in the middle of a transfer. This function
  // therefore frees the bus before it probes again.
  //
  // It caches the result, including a failure, because a later probe could
  // configure pins that a driver already uses.
  template <Probe ProbeBoard, gpio_num_t Data, gpio_num_t Clock>
  static i2c_master_bus_handle_t DetectOnce() noexcept {
    static const auto kBus = Detect(ProbeBoard, Data, Clock);
    return kBus;
  }

 private:
  static i2c_master_bus_handle_t Detect(Probe probe, gpio_num_t data, gpio_num_t clock) noexcept {
    i2c_master_bus_handle_t bus = nullptr;
    (void)TryAgain(
        1 + kMoreProbes,
        [probe, &bus] {
          bus = probe();
          return bus != nullptr;
        },
        [data, clock] {
          FreeI2cPins(data, clock);
          esp_rom_delay_us(kProbeAgainUs);
        });
    return bus;
  }

  Probe probe_;
};

}  // namespace bn::hw
