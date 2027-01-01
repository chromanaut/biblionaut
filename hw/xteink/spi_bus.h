#pragma once

#include <driver/gpio.h>
#include <driver/spi_master.h>

#include <cstddef>

// The SPI bus that the panel and the SD card share, on the same pins in the X4
// and the X3.

namespace bn::hw {

inline constexpr spi_host_device_t kSharedSpiHost = SPI2_HOST;

// The SD card's select line, held low while the firmware addresses the card.
inline constexpr gpio_num_t kPinSdCardSelect = GPIO_NUM_12;
inline constexpr gpio_num_t kPinPanelSelect = GPIO_NUM_21;

// The longest transfer: a band of 80 rows for the panel.
inline constexpr std::size_t kSpiMaxTransferBytes = 8000;

// Sets up the bus on the first call, and switches an SD card to the mode in
// which it ignores the bus unless it is selected. Returns false if the bus
// could not be set up, and then also in every later call. Call it from one
// task.
[[nodiscard]] bool StartSharedSpiBus() noexcept;

}  // namespace bn::hw
