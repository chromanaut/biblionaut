#include "xteink/board.h"

#include <driver/gpio.h>
#include <driver/i2c_master.h>
#include <esp_log.h>
#include <esp_rom_sys.h>

#include <array>
#include <cstddef>
#include <cstdint>

#include "hw/platform.h"

// The way this code distinguishes an X3 from an X4, which chips it looks for
// and what each must answer to count, follows CrossPoint (see THIRD_PARTY.md),
// which distinguishes them the same way. The code is our own.

namespace bn::hw {

namespace {

// The X3's I2C wires. On an X4 the first is the line that reports USB
// attached, and the second carries the battery's voltage, halved.
constexpr gpio_num_t kPinData = GPIO_NUM_20;
constexpr gpio_num_t kPinClock = GPIO_NUM_0;
constexpr std::uint32_t kClockHz = 400000;
// The timeout for each read. The driver waits in FreeRTOS's ticks, rounded
// down, and a tick here is 10 ms: a timeout shorter than one tick is no time
// at all, and every read fails (6 ms did, on an X3). On an X4 a read can
// only fail.
constexpr int kTimeoutMs = 20;

constexpr std::uint8_t kGauge = 0x55;                          // Fuel gauge.
constexpr std::uint8_t kGaugeCharge = 0x2C;                    // Percent, two bytes.
constexpr std::uint8_t kGaugeVoltage = 0x08;                   // Millivolts, two bytes.
constexpr std::uint8_t kClock = 0x68;                          // Real-time clock.
constexpr std::uint8_t kClockSeconds = 0x00;                   // In BCD.
constexpr std::array<std::uint8_t, 2> kMotion = {0x6B, 0x6A};  // Motion sensor, at either.
constexpr std::uint8_t kMotionIdentity = 0x00;
constexpr std::uint8_t kMotionIdentityValue = 0x05;

bool Read(i2c_master_bus_handle_t bus, std::uint8_t address, std::uint8_t reg, std::uint8_t* out,
          std::size_t count) noexcept {
  i2c_device_config_t config = {};
  config.dev_addr_length = I2C_ADDR_BIT_LEN_7;
  config.device_address = address;
  config.scl_speed_hz = kClockHz;
  i2c_master_dev_handle_t device = nullptr;
  if (i2c_master_bus_add_device(bus, &config, &device) != ESP_OK) {
    return false;
  }
  const bool read = i2c_master_transmit_receive(device, &reg, 1, out, count, kTimeoutMs) == ESP_OK;
  i2c_master_bus_rm_device(device);
  return read;
}

bool GaugeAnswers(i2c_master_bus_handle_t bus) noexcept {
  std::array<std::uint8_t, 2> word{};
  if (!Read(bus, kGauge, kGaugeCharge, word.data(), word.size())) {
    return false;
  }
  const unsigned charge = word[0] | (static_cast<unsigned>(word[1]) << 8U);
  if (charge > 100 || !Read(bus, kGauge, kGaugeVoltage, word.data(), word.size())) {
    return false;
  }
  const unsigned millivolts = word[0] | (static_cast<unsigned>(word[1]) << 8U);
  return millivolts >= 2500 && millivolts <= 5000;
}

bool ClockAnswers(i2c_master_bus_handle_t bus) noexcept {
  std::uint8_t seconds = 0;
  if (!Read(bus, kClock, kClockSeconds, &seconds, 1)) {
    return false;
  }
  // Two digits of BCD, ignoring the top bit, which is a flag on some clocks.
  const unsigned value = seconds;
  return ((value >> 4U) & 0x07U) <= 5 && (value & 0x0FU) <= 9;
}

bool MotionAnswers(i2c_master_bus_handle_t bus) noexcept {
  for (const std::uint8_t address : kMotion) {
    std::uint8_t identity = 0;
    if (Read(bus, address, kMotionIdentity, &identity, 1) && identity == kMotionIdentityValue) {
      return true;
    }
  }
  return false;
}

// How many of the three chips answer, in one look.
int Look() noexcept {
  i2c_master_bus_config_t config = {};
  config.i2c_port = I2C_NUM_0;
  config.sda_io_num = kPinData;
  config.scl_io_num = kPinClock;
  config.clk_source = I2C_CLK_SRC_DEFAULT;
  config.glitch_ignore_cnt = 7;
  config.flags.enable_internal_pullup = 1;
  i2c_master_bus_handle_t bus = nullptr;
  int answered = 0;
  if (i2c_new_master_bus(&config, &bus) == ESP_OK) {
    answered = (GaugeAnswers(bus) ? 1 : 0) + (ClockAnswers(bus) ? 1 : 0) + (MotionAnswers(bus) ? 1 : 0);
    i2c_del_master_bus(bus);
  }
  // Returns the pins to plain inputs, as they were: on an X4 the firmware
  // reads them as levels.
  for (const gpio_num_t pin : {kPinData, kPinClock}) {
    gpio_reset_pin(pin);
    gpio_set_direction(pin, GPIO_MODE_INPUT);
    gpio_set_pull_mode(pin, GPIO_FLOATING);
  }
  return answered;
}

Board Decide() noexcept {
  // On an X4 every read fails, and the I2C driver would log each failure to
  // the console.
  esp_log_level_set("i2c.master", ESP_LOG_NONE);
  const int first = Look();
  esp_rom_delay_us(2000);
  const int second = Look();
  esp_log_level_set("i2c.master", ESP_LOG_INFO);
  return first >= 2 && second >= 2 ? Board::kX3 : Board::kX4;
}

}  // namespace

const char* BoardName(Board board) noexcept { return board == Board::kX3 ? "x3" : "x4"; }

Board FindBoard() noexcept {
  static const Board kBoard = Decide();
  return kBoard;
}

const char* DeviceFound() noexcept { return BoardName(FindBoard()); }

}  // namespace bn::hw
