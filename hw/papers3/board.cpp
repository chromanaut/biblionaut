#include "papers3/board.h"

#include <driver/gpio.h>
#include <driver/i2c_master.h>
#include <esp_err.h>
#include <esp_heap_caps.h>
#include <esp_rom_sys.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <utility>

#include "core/power.h"
#include "hw/platform.h"
#include "papers3/power.h"

namespace bn::hw {

namespace {

constexpr gpio_num_t kPinData = GPIO_NUM_41;
constexpr gpio_num_t kPinClock = GPIO_NUM_42;
constexpr std::uint32_t kClockHz = 400000;
// As on the T5 (t5/board.cpp): a timeout shorter than FreeRTOS's tick is no
// time at all.
constexpr int kTimeoutMs = 20;

// The panel's power pins (board.h), each low while the panel is off.
constexpr gpio_num_t kPinPanelLogic = GPIO_NUM_45;  // EPD_PWR.
constexpr gpio_num_t kPinPanelHigh = GPIO_NUM_46;   // BST_EN.

// The clock: a BM8563, whose registers are a PCF8563's. Register 0x02 holds
// the seconds in BCD below its top bit.
constexpr std::uint8_t kClock = 0x51;
constexpr std::uint8_t kClockSeconds = 0x02;
// The motion sensor: Bosch's BMI270, whose register 0x00 is its chip ID.
constexpr std::uint8_t kMotion = 0x68;
constexpr std::uint8_t kMotionChipId = 0x00;
constexpr std::uint8_t kBmi270Id = 0x24;
// Goodix's GT911, at either address, with four bytes of its name at 0x8140.
constexpr std::array<std::uint8_t, 2> kTouch = {0x14, 0x5D};
constexpr std::uint16_t kTouchProduct = 0x8140;

std::atomic<bool> looked{false};
bool found = false;
i2c_master_bus_handle_t bus = nullptr;

bool AddDevice(std::uint8_t address, i2c_master_dev_handle_t& device) noexcept {
  i2c_device_config_t config = {};
  config.dev_addr_length = I2C_ADDR_BIT_LEN_7;
  config.device_address = address;
  config.scl_speed_hz = kClockHz;
  return i2c_master_bus_add_device(bus, &config, &device) == ESP_OK;
}

// Reads `count` bytes from register `reg` of the device at `address`.
bool Read(std::uint8_t address, std::uint8_t reg, std::uint8_t* out, std::size_t count) noexcept {
  i2c_master_dev_handle_t device = nullptr;
  if (!AddDevice(address, device)) {
    return false;
  }
  const bool read = i2c_master_transmit_receive(device, &reg, 1, out, count, kTimeoutMs) == ESP_OK;
  i2c_master_bus_rm_device(device);
  return read;
}

// Whether the clock returns seconds in BCD.
bool ClockAnswers() noexcept {
  std::uint8_t seconds = 0xFF;
  if (!Read(kClock, kClockSeconds, &seconds, 1)) {
    return false;
  }
  const unsigned bcd = unsigned{seconds} & 0x7FU;
  return (bcd & 0x0FU) <= 9 && (bcd >> 4U) <= 5;
}

// Whether the motion sensor returns its chip ID.
bool MotionAnswers() noexcept {
  std::uint8_t id = 0;
  return Read(kMotion, kMotionChipId, &id, 1) && id == kBmi270Id;
}

bool LooksLikePaperS3() noexcept { return ClockAnswers() && MotionAnswers(); }

// Holds the panel's two power pins low, as outputs whose level can also be
// read back (SayPanelPins()).
void HoldPanelOff() noexcept {
  gpio_config_t config = {};
  config.pin_bit_mask =
      (1ULL << unsigned{std::to_underlying(kPinPanelLogic)}) | (1ULL << unsigned{std::to_underlying(kPinPanelHigh)});
  config.mode = GPIO_MODE_INPUT_OUTPUT;
  gpio_set_level(kPinPanelLogic, 0);
  gpio_set_level(kPinPanelHigh, 0);
  gpio_config(&config);
  gpio_set_level(kPinPanelLogic, 0);
  gpio_set_level(kPinPanelHigh, 0);
}

void Look() noexcept {
  i2c_master_bus_config_t config = {};
  config.i2c_port = I2C_NUM_0;
  config.sda_io_num = kPinData;
  config.scl_io_num = kPinClock;
  config.clk_source = I2C_CLK_SRC_DEFAULT;
  config.glitch_ignore_cnt = 7;
  config.flags.enable_internal_pullup = true;
  if (i2c_new_master_bus(&config, &bus) != ESP_OK) {
    bus = nullptr;
    return;
  }
  bool papers3 = LooksLikePaperS3();
  esp_rom_delay_us(2000);
  papers3 = papers3 && LooksLikePaperS3();
  if (!papers3) {
    // Not a PaperS3: release the pins, and do nothing more with them.
    i2c_del_master_bus(bus);
    bus = nullptr;
    return;
  }
  HoldPanelOff();
  found = true;
}

void SayAnswering() noexcept {
  char line[160];
  std::size_t length = 0;
  for (std::uint8_t address = 0x08; address < 0x78; ++address) {
    if (i2c_master_probe(bus, address, kTimeoutMs) == ESP_OK && length + 6 < sizeof(line)) {
      length += static_cast<std::size_t>(std::snprintf(line + length, sizeof(line) - length, " 0x%02X", address));
    }
  }
  line[length] = '\0';
  esp_rom_printf("PaperS3: devices answer on I2C at%s\n", length == 0 ? " no address" : line);
}

void SayClock() noexcept {
  std::array<std::uint8_t, 16> registers{};
  if (!Read(kClock, 0x00, registers.data(), registers.size())) {
    esp_rom_printf("PaperS3: clock: the read failed\n");
    return;
  }
  char line[64];
  std::size_t length = 0;
  for (const std::uint8_t value : registers) {
    length += static_cast<std::size_t>(std::snprintf(line + length, sizeof(line) - length, " %02X", value));
  }
  esp_rom_printf("PaperS3: clock: registers 00 to 0F:%s\n", line);
}

void SayMotion() noexcept {
  std::uint8_t id = 0;
  if (!Read(kMotion, kMotionChipId, &id, 1)) {
    esp_rom_printf("PaperS3: motion sensor: the read failed\n");
    return;
  }
  esp_rom_printf("PaperS3: motion sensor: chip ID %02X%s\n", id, id == kBmi270Id ? ", a BMI270" : "");
}

void SayTouch() noexcept {
  for (const std::uint8_t address : kTouch) {
    i2c_master_dev_handle_t device = nullptr;
    if (!AddDevice(address, device)) {
      continue;
    }
    const std::array<std::uint8_t, 2> reg = {static_cast<std::uint8_t>(kTouchProduct >> 8U),
                                             static_cast<std::uint8_t>(kTouchProduct & 0xFFU)};
    std::array<std::uint8_t, 4> product{};
    const bool read = i2c_master_transmit_receive(device, reg.data(), reg.size(), product.data(), product.size(),
                                                  kTimeoutMs) == ESP_OK;
    i2c_master_bus_rm_device(device);
    if (read) {
      esp_rom_printf("PaperS3: touch: at 0x%02X, product %02X %02X %02X %02X\n", address, product[0], product[1],
                     product[2], product[3]);
      return;
    }
  }
  esp_rom_printf("PaperS3: touch: no answer at 0x14 or 0x5D\n");
}

void SayPower() noexcept {
  core::Power& power = PaperS3Power();
  if (!power.Start()) {
    esp_rom_printf("PaperS3: battery: the converter could not be set up\n");
    return;
  }
  const core::BatteryReading battery = power.Battery();
  esp_rom_printf("PaperS3: battery: %u mV (%u to %u)%s; USB power %s (%d mV on USB_DET); %s\n",
                 unsigned{battery.millivolts}, unsigned{battery.least}, unsigned{battery.most},
                 battery.calibrated ? "" : ", uncalibrated", power.ExternalPower() ? "present" : "absent",
                 PaperS3UsbDetectMillivolts(), PaperS3Charging() ? "charging" : "not charging");
}

void SayPanelPins() noexcept {
  esp_rom_printf("PaperS3: panel's power pins: logic (GPIO45) %s, high voltages (GPIO46) %s\n",
                 gpio_get_level(kPinPanelLogic) == 0 ? "low, off" : "HIGH",
                 gpio_get_level(kPinPanelHigh) == 0 ? "low, off" : "HIGH");
}

void SayPsram() noexcept {
  const std::size_t total = heap_caps_get_total_size(MALLOC_CAP_SPIRAM);
  if (total == 0) {
    esp_rom_printf("PaperS3: PSRAM: none\n");
    return;
  }
  // A quarter of a megabyte written with a pattern and read back.
  constexpr std::size_t kTried = 256 * 1024;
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
      "PaperS3: PSRAM: %u KB, %u KB free; 256 KB written and read back %s\n", static_cast<unsigned>(total / 1024),
      static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024), right ? "correctly" : "WRONG");
}

}  // namespace

bool IsPaperS3() noexcept {
  if (!looked.load(std::memory_order_acquire)) {
    Look();
    looked.store(true, std::memory_order_release);
  }
  return found;
}

i2c_master_bus_handle_t PaperS3Bus() noexcept { return IsPaperS3() ? bus : nullptr; }

void SayPaperS3Board() noexcept {
  if (!IsPaperS3()) {
    esp_rom_printf("PaperS3: this is not a PaperS3 (no BM8563 and BMI270 on GPIO 41 and 42)\n");
    return;
  }
  SayAnswering();
  SayClock();
  SayMotion();
  SayTouch();
  SayPower();
  SayPanelPins();
  SayPsram();
}

const char* DeviceFound() noexcept { return IsPaperS3() ? "papers3" : "not a papers3"; }

}  // namespace bn::hw
