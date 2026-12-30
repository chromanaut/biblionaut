#include "port_model.h"

#include <driver/gpio.h>
#include <driver/i2c_master.h>
#include <driver/usb_serial_jtag.h>
#include <esp_efuse.h>
#include <esp_efuse_table.h>
#include <esp_err.h>
#include <esp_heap_caps.h>
#include <esp_private/esp_gpio_reserve.h>
#include <esp_rom_sys.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <hal/gpio_ll.h>
#include <soc/gpio_struct.h>

#include <algorithm>
#include <array>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "core/power.h"
#include "device_config.h"
#include "devices.h"
#include "esp32/i2c_board.h"
#include "esp32/light_sleep.h"
#include "esp32/loop.h"
#include "hw/platform.h"
#include "metalio4plus/board.h"
#include "papers3/board.h"
#include "t5/board.h"

struct i2c_master_bus {
  int devices = 0;
};
struct i2c_master_dev {
  unsigned address = 0;
  i2c_master_bus_handle_t bus = nullptr;
};
struct esp_timer {
  esp_timer_create_args_t args = {};
  std::int64_t periodUs = 0;
  std::int64_t nextUs = 0;
  bool running = false;
};
struct QueueDefinition {
  std::size_t length = 0;
  std::size_t itemSize = 0;
  std::deque<std::vector<std::uint8_t>> items;
};

namespace bn::test::port {

namespace {

struct Later {
  std::int64_t atUs = 0;
  std::function<void()> what;
};

std::vector<std::unique_ptr<esp_timer>>& Timers() {
  static std::vector<std::unique_ptr<esp_timer>> timers;
  return timers;
}

std::vector<Later>& Planned() {
  static std::vector<Later> planned;
  return planned;
}

// The clock pin of the I2C bus that was made last, and its level.
int clockPin = -1;
bool clockHigh = true;

// The part at the other end of a transfer, or null if it does not answer.
Part* Reach(i2c_master_dev_handle_t device, bool write) {
  OnBus();
  ++Board().transfers[device->address];
  if (Board().clocksToFreeData > 0 || (Board().loses && Board().loses(device->address, write))) {
    return nullptr;
  }
  const auto found = Board().parts.find(device->address);
  return found == Board().parts.end() || !found->second.answers ? nullptr : &found->second;
}

}  // namespace

void Part::SetWord(unsigned reg, int value) {
  registers[reg] = static_cast<std::uint8_t>(static_cast<unsigned>(value) & 0xFFU);
  registers[reg + 1] = static_cast<std::uint8_t>((static_cast<unsigned>(value) >> 8U) & 0xFFU);
}

Model& Board() {
  static Model model;
  return model;
}

void Pass(std::int64_t us) {
  Model& board = Board();
  const std::int64_t until = board.nowUs + us;
  for (;;) {
    auto& planned = Planned();
    const auto next = std::ranges::min_element(planned, {}, &Later::atUs);
    esp_timer* due = nullptr;
    for (const auto& timer : Timers()) {
      if (timer->running && timer->nextUs <= until && (due == nullptr || timer->nextUs < due->nextUs)) {
        due = timer.get();
      }
    }
    if (next != planned.end() && next->atUs <= until && (due == nullptr || next->atUs <= due->nextUs)) {
      board.nowUs = std::max(board.nowUs, next->atUs);
      const std::function<void()> what = std::move(next->what);
      planned.erase(next);
      what();
    } else if (due != nullptr) {
      board.nowUs = std::max(board.nowUs, due->nextUs);
      due->nextUs += due->periodUs;
      ++board.timersRunning;
      due->args.callback(due->args.arg);
      --board.timersRunning;
    } else {
      break;
    }
  }
  board.nowUs = std::max(board.nowUs, until);
}

void At(std::int64_t us, std::function<void()> what) { Planned().push_back({Board().nowUs + us, std::move(what)}); }

void Note(const std::string& event) { Board().events.push_back(event); }

void OnBus() {
  if (Board().timersRunning != 0 && Board().onBusFromTimer) {
    Board().onBusFromTimer();
  }
}

}  // namespace bn::test::port

using bn::test::port::Board;
using bn::test::port::Part;

int esp_rom_printf(const char* format, ...) {
  std::array<char, 512> line{};
  std::va_list arguments{};
  va_start(arguments, format);
  const int length = std::vsnprintf(line.data(), line.size(), format, arguments);
  va_end(arguments);
  Board().console += line.data();
  return length;
}

// A restart ends the program, so the test runs what leads to one as a death
// test, and reads the events from the error output.
void esp_restart() {
  std::string events = "events:";
  for (const std::string& event : Board().events) {
    events += " " + event + ";";
  }
  (void)std::fprintf(stderr, "%s restart\n", events.c_str());
  (void)std::fflush(stderr);
  std::_Exit(0);
}

std::int64_t esp_timer_get_time() { return Board().nowUs; }

esp_err_t esp_timer_create(const esp_timer_create_args_t* args, esp_timer_handle_t* timer) {
  auto made = std::make_unique<esp_timer>();
  made->args = *args;
  *timer = made.get();
  bn::test::port::Timers().push_back(std::move(made));
  return ESP_OK;
}

esp_err_t esp_timer_start_periodic(esp_timer_handle_t timer, std::uint64_t periodUs) {
  timer->periodUs = static_cast<std::int64_t>(periodUs);
  timer->nextUs = Board().nowUs + timer->periodUs;
  timer->running = true;
  return ESP_OK;
}

esp_err_t esp_timer_stop_blocking(esp_timer_handle_t timer, std::uint32_t /*timeoutTicks*/) {
  if (timer == nullptr) {
    return ESP_ERR_INVALID_ARG;
  }
  timer->running = false;
  return ESP_OK;
}

const esp_efuse_desc_t* ESP_EFUSE_MAC[] = {nullptr};

esp_err_t esp_efuse_read_field_blob(const esp_efuse_desc_t* field[], void* to, std::size_t bits) {
  const std::span<const std::uint8_t> mac(Board().factoryMac);
  if (field != ESP_EFUSE_MAC || bits != mac.size() * 8) {
    return ESP_ERR_INVALID_ARG;
  }
  std::memcpy(to, mac.data(), mac.size());
  return ESP_OK;
}

void vTaskDelay(TickType_t ticks) { bn::test::port::Pass(std::int64_t{ticks} * 1000); }
void esp_rom_delay_us(std::uint32_t us) { bn::test::port::Pass(us); }

SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t* memory) { return memory; }
BaseType_t xSemaphoreTake(SemaphoreHandle_t /*semaphore*/, TickType_t /*wait*/) { return pdTRUE; }
BaseType_t xSemaphoreGive(SemaphoreHandle_t /*semaphore*/) { return pdTRUE; }

void* heap_caps_malloc(std::size_t /*bytes*/, std::uint32_t /*caps*/) { return nullptr; }
void heap_caps_free(void* /*memory*/) {}
std::size_t heap_caps_get_total_size(std::uint32_t /*caps*/) { return 0; }
std::size_t heap_caps_get_free_size(std::uint32_t /*caps*/) { return 0; }

std::uint64_t esp_gpio_revoke(std::uint64_t /*pins*/) { return 0; }
esp_err_t gpio_config(const gpio_config_t* config) {
  for (int pin = 0; pin < 64; ++pin) {
    if (config->mode == GPIO_MODE_OUTPUT && (config->pin_bit_mask >> static_cast<unsigned>(pin) & 1U) != 0) {
      Board().drivenPins.insert(pin);
    }
  }
  return ESP_OK;
}
esp_err_t gpio_set_direction(gpio_num_t pin, gpio_mode_t mode) {
  if (mode == GPIO_MODE_OUTPUT) {
    Board().drivenPins.insert(int{pin});
  }
  return ESP_OK;
}
esp_err_t gpio_set_level(gpio_num_t pin, std::uint32_t /*level*/) {
  Board().drivenPins.insert(int{pin});
  return ESP_OK;
}
esp_err_t gpio_hold_dis(gpio_num_t /*pin*/) { return ESP_OK; }
int gpio_get_level(gpio_num_t pin) {
  const auto found = Board().pins.find(int{pin});
  return found == Board().pins.end() ? 1 : found->second;
}

gpio_dev_t GPIO;

void gpio_ll_set_level(gpio_dev_t* /*hw*/, std::uint32_t pin, std::uint32_t level) {
  if (static_cast<int>(pin) != bn::test::port::clockPin) {
    return;
  }
  if (level != 0 && !std::exchange(bn::test::port::clockHigh, true)) {
    int& counter = Board().clocksToFreeData > 0 ? Board().clocksToFreeData : Board().clocksWithDataHigh;
    counter += Board().clocksToFreeData > 0 ? -1 : 1;
  } else if (level == 0) {
    bn::test::port::clockHigh = false;
  }
}
int gpio_ll_get_level(gpio_dev_t* /*hw*/, std::uint32_t pin) {
  if (static_cast<int>(pin) == bn::test::port::clockPin) {
    return bn::test::port::clockHigh ? 1 : 0;
  }
  return Board().clocksToFreeData == 0 ? 1 : 0;
}
void gpio_ll_od_enable(gpio_dev_t* /*hw*/, std::uint32_t /*pin*/) {}
void gpio_ll_input_enable(gpio_dev_t* /*hw*/, std::uint32_t /*pin*/) {}
void gpio_ll_output_enable(gpio_dev_t* /*hw*/, std::uint32_t /*pin*/) {}
void gpio_ll_set_output_signal_matrix_source(gpio_dev_t* /*hw*/, std::uint32_t /*pin*/, std::uint32_t /*signal*/,
                                             bool /*inverted*/) {}
void gpio_ll_set_output_enable_ctrl(gpio_dev_t* /*hw*/, std::uint8_t /*pin*/, bool /*byPeripheral*/,
                                    bool /*inverted*/) {}

bool usb_serial_jtag_is_connected() { return Board().computerConnected; }

// The chip has one I2C unit, which serves one bus at a time.
esp_err_t i2c_new_master_bus(const i2c_master_bus_config_t* config, i2c_master_bus_handle_t* bus) {
  if (Board().openBuses != 0) {
    return ESP_FAIL;
  }
  Board().openBuses = 1;
  bn::test::port::clockPin = int{config->scl_io_num};
  *bus = std::make_unique<i2c_master_bus>().release();
  return ESP_OK;
}

esp_err_t i2c_del_master_bus(i2c_master_bus_handle_t bus) {
  if (bus->devices != 0) {
    return ESP_FAIL;
  }
  const std::unique_ptr<i2c_master_bus> owned(bus);
  --Board().openBuses;
  return ESP_OK;
}

esp_err_t i2c_master_probe(i2c_master_bus_handle_t /*bus*/, std::uint16_t address, int /*timeoutMs*/) {
  i2c_master_dev device{.address = address, .bus = nullptr};
  return bn::test::port::Reach(&device, true) == nullptr ? ESP_FAIL : ESP_OK;
}

esp_err_t i2c_master_bus_add_device(i2c_master_bus_handle_t bus, const i2c_device_config_t* config,
                                    i2c_master_dev_handle_t* device) {
  *device = std::make_unique<i2c_master_dev>(i2c_master_dev{.address = config->device_address, .bus = bus}).release();
  ++bus->devices;
  return ESP_OK;
}

esp_err_t i2c_master_bus_rm_device(i2c_master_dev_handle_t device) {
  const std::unique_ptr<i2c_master_dev> owned(device);
  --owned->bus->devices;
  return ESP_OK;
}

esp_err_t i2c_master_transmit(i2c_master_dev_handle_t device, const std::uint8_t* bytes, std::size_t count,
                              int /*timeoutMs*/) {
  Part* part = bn::test::port::Reach(device, true);
  if (part == nullptr) {
    return ESP_FAIL;
  }
  // The GT911 has addresses of two bytes, and every other part of one.
  const bool wide = device->address == 0x5D || device->address == 0x14;
  const std::size_t first = wide ? 2 : 1;
  const unsigned reg = wide ? (unsigned{bytes[0]} << 8U) | unsigned{bytes[1]} : unsigned{bytes[0]};
  for (std::size_t i = first; i < count; ++i) {
    part->registers[reg + static_cast<unsigned>(i - first)] = bytes[i];
  }
  return ESP_OK;
}

esp_err_t i2c_master_transmit_receive(i2c_master_dev_handle_t device, const std::uint8_t* out, std::size_t outCount,
                                      std::uint8_t* in, std::size_t inCount, int /*timeoutMs*/) {
  Part* part = bn::test::port::Reach(device, false);
  if (part == nullptr) {
    return ESP_FAIL;
  }
  unsigned reg = 0;
  for (std::size_t i = 0; i < outCount; ++i) {
    reg = (reg << 8U) | unsigned{out[i]};
  }
  for (std::size_t i = 0; i < inCount; ++i) {
    const auto found = part->registers.find(reg + static_cast<unsigned>(i));
    in[i] = found == part->registers.end() ? std::uint8_t{0} : found->second;
  }
  return ESP_OK;
}

QueueHandle_t xQueueCreateStatic(UBaseType_t length, UBaseType_t itemSize, std::uint8_t* /*storage*/,
                                 StaticQueue_t* /*control*/) {
  static std::vector<std::unique_ptr<QueueDefinition>> queues;
  queues.push_back(
      std::make_unique<QueueDefinition>(QueueDefinition{.length = length, .itemSize = itemSize, .items = {}}));
  return queues.back().get();
}
BaseType_t xQueueSend(QueueHandle_t queue, const void* item, TickType_t /*wait*/) {
  if (queue->items.size() == queue->length) {
    return 0;
  }
  const auto* bytes = static_cast<const std::uint8_t*>(item);
  queue->items.emplace_back(bytes, bytes + queue->itemSize);
  return pdTRUE;
}
BaseType_t xQueueReceive(QueueHandle_t queue, void* item, TickType_t /*wait*/) {
  if (queue->items.empty()) {
    return 0;
  }
  std::ranges::copy(queue->items.front(), static_cast<std::uint8_t*>(item));
  queue->items.pop_front();
  return pdTRUE;
}
UBaseType_t uxQueueSpacesAvailable(QueueHandle_t queue) {
  return static_cast<UBaseType_t>(queue->length - queue->items.size());
}

namespace bn::hw {

namespace {

i2c_master_bus_handle_t Bus() noexcept {
  static i2c_master_bus only;
  return &only;
}

}  // namespace

void WakeLoop() noexcept {}

// The model has no power management, so the chip never sleeps by itself, and
// there are no locks to hold: it only counts the holds.
void KeepPinThroughSleep(gpio_num_t /*pin*/) noexcept {}
void KeepPullUpThroughSleep(gpio_num_t /*pin*/) noexcept {}
bool SetModeAtFullSpeed(core::PowerMode mode, int /*mhz*/, LightSleepCount& /*sleeps*/) noexcept {
  return mode == core::PowerMode::kAwake;
}
AwakeHold::AwakeHold(const char* /*name*/) noexcept {}
void AwakeHold::Hold() noexcept {
  Board().awakeHolds += held_ ? 0 : 1;
  held_ = speed_ == nullptr && awake_ == nullptr;
}
void AwakeHold::Release() noexcept {
  Board().awakeHolds -= held_ ? 1 : 0;
  held_ = false;
}

core::ByteSink& SystemSerial() noexcept { return Board().serial; }

const I2cBoard kMetalio4PlusBoard{Bus};
const I2cBoard kPaperS3Board{Bus};
const I2cBoard kT5Board{Bus};

// Of the ports in this program, only the Metalio E-Ink 4 Plus's power port asks.
const DeviceConfig& SystemDevice() noexcept { return kMetalio4PlusConfig; }

bool ReadT5Keys(std::uint8_t& port1) noexcept {
  port1 = 0xFF;
  return true;
}

}  // namespace bn::hw
