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

#include "core/date_time.h"
#include "core/power.h"
#include "core/wall_clock.h"

namespace bn::hw {

namespace {

// The seconds of a PCF8563 or a BM8563.
constexpr std::uint8_t kClockSeconds = 0x02;
// The SC7A20H's two addresses, and its WHO_AM_I register.
constexpr std::array<std::uint8_t, 2> kMotionAddresses = {0x19, 0x18};
constexpr std::uint8_t kMotionWhoAmI = 0x0F;

}  // namespace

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

namespace {

esp_err_t AddPart(i2c_master_bus_handle_t bus, std::uint8_t address, i2c_master_dev_handle_t& device) noexcept {
  i2c_device_config_t config = {};
  config.dev_addr_length = I2C_ADDR_BIT_LEN_7;
  config.device_address = address;
  config.scl_speed_hz = kBoardI2cHz;
  return i2c_master_bus_add_device(bus, &config, &device);
}

}  // namespace

bool AddI2cPart(i2c_master_bus_handle_t bus, std::uint8_t address, i2c_master_dev_handle_t& device) noexcept {
  return AddPart(bus, address, device) == ESP_OK;
}

esp_err_t ReadI2cPartStatus(i2c_master_bus_handle_t bus, std::uint8_t address, std::uint8_t reg, std::uint8_t* out,
                            std::size_t count) noexcept {
  i2c_master_dev_handle_t device = nullptr;
  const auto added = AddPart(bus, address, device);
  if (added != ESP_OK) {
    return added;
  }
  const auto status = i2c_master_transmit_receive(device, &reg, 1, out, count, kBoardI2cTimeoutMs);
  i2c_master_bus_rm_device(device);
  return status;
}

bool ReadI2cPart(i2c_master_bus_handle_t bus, std::uint8_t address, std::uint8_t reg, std::uint8_t* out,
                 std::size_t count) noexcept {
  return ReadI2cPartStatus(bus, address, reg, out, count) == ESP_OK;
}

bool I2cClockAnswers(i2c_master_bus_handle_t bus, std::uint8_t address) noexcept {
  std::uint8_t seconds = 0xFF;
  if (!ReadI2cPart(bus, address, kClockSeconds, &seconds, 1)) {
    return false;
  }
  const unsigned bcd = unsigned{seconds} & 0x7FU;
  return (bcd & 0x0FU) <= 9 && (bcd >> 4U) <= 5;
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

void SayWallClock(const char* board, core::WallClock& clock) noexcept {
  const auto time = clock.Read();
  if (time) {
    esp_rom_printf("%s: clock: %s\n", board, core::TextOfTime(*time).data());
  } else {
    esp_rom_printf("%s: clock: %s\n", board, core::WallClockStatusName(time.error()));
  }
}

void SayI2cMotion(const char* board, i2c_master_bus_handle_t bus) noexcept {
  for (const std::uint8_t address : kMotionAddresses) {
    std::uint8_t id = 0;
    if (ReadI2cPart(bus, address, kMotionWhoAmI, &id, 1)) {
      esp_rom_printf("%s: motion sensor: at 0x%02X, WHO_AM_I %02X\n", board, address, id);
      return;
    }
  }
  esp_rom_printf("%s: motion sensor: no answer at 0x19 or 0x18\n", board);
}

void SayBattery(const char* board, core::Power& power) noexcept {
  if (!power.Start()) {
    esp_rom_printf("%s: battery: the gauge does not answer\n", board);
    return;
  }
  const core::BatteryReading battery = power.Battery();
  const core::BatteryCurrent current = power.Current();
  if (battery.ok) {
    esp_rom_printf("%s: battery: %u mV", board, unsigned{battery.millivolts});
  } else {
    esp_rom_printf("%s: battery: voltage unavailable", board);
  }
  if (current.ok) {
    esp_rom_printf(", %d mA, %u of %u mAh (%u percent)\n", int{current.milliamps}, unsigned{current.remainingMah},
                   unsigned{current.fullMah}, unsigned{current.percent});
  } else {
    esp_rom_printf(", current and charge unavailable\n");
  }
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
