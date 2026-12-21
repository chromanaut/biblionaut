#pragma once

#include <driver/gpio.h>
#include <driver/spi_master.h>

#include <cstddef>

// The SPI bus that the panel and the SD card share. Both supported devices
// wire it to the same pins.

namespace bn::hw {

inline constexpr spi_host_device_t kSharedSpiHost = SPI2_HOST;

// The SD card's select line, held low while the firmware addresses the card.
inline constexpr gpio_num_t kPinSdCardSelect = GPIO_NUM_12;
inline constexpr gpio_num_t kPinPanelSelect = GPIO_NUM_21;

// The most that one transfer carries: a band of 80 rows for the panel.
inline constexpr std::size_t kSpiMaxTransferBytes = 8000;

// Sets up the bus on the first call, and commands an SD card to stay off it.
// Returns false if the bus could not be set up.
[[nodiscard]] bool StartSharedSpiBus() noexcept;

}  // namespace bn::hw
