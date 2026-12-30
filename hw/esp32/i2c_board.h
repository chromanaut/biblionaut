#pragma once

#include <driver/gpio.h>
#include <driver/i2c_master.h>
#include <esp_rom_sys.h>

#include <cstdint>

#include "esp32/bare_i2c_pins.h"
#include "parts/try_again.h"

namespace bn::hw {

// These boards keep the I2C bus that identified them. Only a successful
// probe grants access to the bus and permits a driver to use the other
// pins. Call from one task at startup before starting the drivers.
class I2cBoard {
 public:
  // Opens the bus, looks for the board's parts, and prepares the board if it
  // finds them. If it does not, it closes the bus again and returns null, and
  // has driven nothing but the bus's two pins: DetectOnce() may call it again.
  using Probe = i2c_master_bus_handle_t (*)() noexcept;

  // How often DetectOnce() probes again after a probe that failed, and how
  // long it waits before each. Both were chosen, not measured.
  static constexpr int kMoreProbes = 3;
  static constexpr std::uint32_t kProbeAgainUs = 5'000;

  explicit constexpr I2cBoard(Probe probe) noexcept : probe_(probe) {}

  [[nodiscard]] i2c_master_bus_handle_t Bus() const noexcept { return probe_(); }
  [[nodiscard]] bool Found() const noexcept { return Bus() != nullptr; }

  // Probes until a probe succeeds, 1 + kMoreProbes times at most, on the bus
  // whose pins are `Data` and `Clock`. One failed transfer fails a probe, and
  // it may say nothing about the board: a part may still be starting, or may
  // hold the data line because the last run ended in the middle of a
  // transfer, so this frees the bus before it probes again.
  //
  // Cache failure too. Repeating a probe later could reconfigure pins while a
  // driver uses them. Each board owns its probe and its startup sequence.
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
