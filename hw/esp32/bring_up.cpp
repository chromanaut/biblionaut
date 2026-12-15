#include "esp32/bring_up.h"

#include <driver/gpio.h>
#include <driver/i2c_master.h>
#include <esp_err.h>
#include <esp_heap_caps.h>
#include <esp_private/esp_gpio_reserve.h>
#include <esp_rom_sys.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>

namespace bn::hw {

i2c_master_bus_handle_t NewBoardI2cBus(gpio_num_t data, gpio_num_t clock) noexcept {
  i2c_master_bus_config_t config = {};
  config.i2c_port = I2C_NUM_0;
  config.sda_io_num = data;
  config.scl_io_num = clock;
  config.clk_source = I2C_CLK_SRC_DEFAULT;
  config.glitch_ignore_cnt = 7;
  config.flags.enable_internal_pullup = true;
  i2c_master_bus_handle_t bus = nullptr;
  return i2c_new_master_bus(&config, &bus) == ESP_OK ? bus : nullptr;
}

bool AddI2cPart(i2c_master_bus_handle_t bus, std::uint8_t address, i2c_master_dev_handle_t& device) noexcept {
  i2c_device_config_t config = {};
  config.dev_addr_length = I2C_ADDR_BIT_LEN_7;
  config.device_address = address;
  config.scl_speed_hz = kBoardI2cHz;
  return i2c_master_bus_add_device(bus, &config, &device) == ESP_OK;
}

bool ReadI2cPart(i2c_master_bus_handle_t bus, std::uint8_t address, std::uint8_t reg, std::uint8_t* out,
                 std::size_t count) noexcept {
  i2c_master_dev_handle_t device = nullptr;
  if (!AddI2cPart(bus, address, device)) {
    return false;
  }
  const bool read = i2c_master_transmit_receive(device, &reg, 1, out, count, kBoardI2cTimeoutMs) == ESP_OK;
  i2c_master_bus_rm_device(device);
  return read;
}

esp_err_t ConfigurePinsAgain(const gpio_config_t& config) noexcept {
  (void)esp_gpio_revoke(config.pin_bit_mask);
  return gpio_config(&config);
}

void SayI2cAnswering(const char* board, i2c_master_bus_handle_t bus) noexcept {
  char line[160];
  std::size_t length = 0;
  for (std::uint8_t address = 0x08; address < 0x78; ++address) {
    if (i2c_master_probe(bus, address, kBoardI2cTimeoutMs) == ESP_OK && length + 6 < sizeof(line)) {
      length += static_cast<std::size_t>(std::snprintf(line + length, sizeof(line) - length, " 0x%02X", address));
    }
  }
  line[length] = '\0';
  esp_rom_printf("%s: devices answer on I2C at%s\n", board, length == 0 ? " no address" : line);
}

void SayI2cClock(const char* board, i2c_master_bus_handle_t bus, std::uint8_t address) noexcept {
  std::array<std::uint8_t, 16> registers{};
  if (!ReadI2cPart(bus, address, 0x00, registers.data(), registers.size())) {
    esp_rom_printf("%s: clock: the read failed\n", board);
    return;
  }
  char line[64];
  std::size_t length = 0;
  for (const std::uint8_t value : registers) {
    length += static_cast<std::size_t>(std::snprintf(line + length, sizeof(line) - length, " %02X", value));
  }
  esp_rom_printf("%s: clock: registers 00 to 0F:%s\n", board, line);
}

void SayPsram(const char* board) noexcept {
  const std::size_t total = heap_caps_get_total_size(MALLOC_CAP_SPIRAM);
  if (total == 0) {
    esp_rom_printf("%s: PSRAM: none\n", board);
    return;
  }
  // A quarter of a megabyte written with a pattern and read back.
  constexpr std::size_t kTried = 262144;
  auto* bytes = static_cast<std::uint8_t*>(heap_caps_malloc(kTried, MALLOC_CAP_SPIRAM));
  bool right = bytes != nullptr;
  if (right) {
    for (std::size_t i = 0; i < kTried; ++i) {
      bytes[i] = static_cast<std::uint8_t>((i * 31U) ^ (i >> 8U));
    }
    for (std::size_t i = 0; i < kTried && right; ++i) {
      right = bytes[i] == static_cast<std::uint8_t>((i * 31U) ^ (i >> 8U));
    }
    heap_caps_free(bytes);
  }
  esp_rom_printf(
      "%s: PSRAM: %u KB, %u KB free; 256 KB written and read back %s\n", board, static_cast<unsigned>(total / 1024),
      static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024), right ? "correctly" : "WRONG");
}

}  // namespace bn::hw
