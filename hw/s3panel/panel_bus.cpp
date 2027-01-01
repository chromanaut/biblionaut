#include "s3panel/panel_bus.h"

#include <driver/gpio.h>
#include <esp_err.h>
#include <esp_lcd_io_i80.h>
#include <esp_lcd_panel_io.h>
#include <esp_rom_sys.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <utility>

#include "esp32/bring_up.h"

namespace bn::hw {

namespace {

// The time after which a row counts as late. The bytes of a row take about 16
// us on both panels.
constexpr std::uint64_t kShiftLimitUs = 1'000;

// The most rows that ESP-IDF's driver has room for. If it receives another row
// while both are outstanding, it waits without a limit.
constexpr std::uint32_t kMostOutstanding = 2;

// An interrupt counts as near the fall of the gate clock from this long before
// the end of a row's time until the clock falls.
constexpr std::uint32_t kNearFallUs = 10;

// The stack of the task that creates or frees the bus on the other core.
constexpr std::uint32_t kHelperStackBytes = 4096;

// The S3PanelBus whose Stop() could not free the LCD unit's bus, or null. It is
// atomic because one task may keep a bus that another reclaims: the task that
// measures VCOM, and then the refresh task.
std::atomic<S3PanelBus*> keptBus{nullptr};

constexpr std::uint64_t PinMask(gpio_num_t pin) noexcept {
  return 1ULL << static_cast<unsigned>(std::to_underlying(pin));
}

// Runs `work` in a new task on `core`, and waits for it to end. An interrupt
// that `work` sets up then runs on that core. The task's notification makes its
// result visible to the waiting task.
template <typename Work>
bool RunOnCore(int core, Work work) noexcept {
  struct Call {
    Work* work;
    TaskHandle_t waiter;
    bool result;
  };
  Call call{&work, xTaskGetCurrentTaskHandle(), false};
  const TaskFunction_t entry = [](void* argument) {
    auto* running = static_cast<Call*>(argument);
    running->result = (*running->work)();
    xTaskNotifyGive(running->waiter);
    vTaskDelete(nullptr);
  };
  if (xTaskCreatePinnedToCore(entry, "bn_panel_bus", kHelperStackBytes, &call, uxTaskPriorityGet(nullptr), nullptr,
                              core) != pdPASS) {
    return false;
  }
  (void)ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
  return call.result;
}

}  // namespace

std::uint64_t S3PanelBus::EveryPin() const noexcept {
  std::uint64_t mask = PinMask(pins_.sourceClock) | PinMask(pins_.sourceStart) | PinMask(pins_.dataOrCommand) |
                       PinMask(pins_.latch) | PinMask(pins_.gateClock) | PinMask(pins_.gateStart);
  for (const gpio_num_t pin : pins_.data) {
    mask |= PinMask(pin);
  }
  return mask;
}

// Makes every pin an input without a pull.
void S3PanelBus::LetGo() noexcept {
  gpio_config_t config = {};
  config.pin_bit_mask = EveryPin();
  config.mode = GPIO_MODE_INPUT;
  config.pull_up_en = GPIO_PULLUP_DISABLE;
  config.pull_down_en = GPIO_PULLDOWN_DISABLE;
  (void)ConfigurePinsAgain(config);
  heldLow_ = false;
}

void S3PanelBus::HoldLow() noexcept {
  // Lower the gate clock and the latch first. While both are low, the panel
  // drives no row and latches no codes, even if the other lines change.
  for (const gpio_num_t pin :
       {pins_.gateClock, pins_.latch, pins_.sourceClock, pins_.sourceStart, pins_.dataOrCommand, pins_.gateStart}) {
    gpio_set_level(pin, 0);
  }
  for (const gpio_num_t pin : pins_.data) {
    gpio_set_level(pin, 0);
  }
  // As plain outputs, the bus's pins have the levels set above, and ignore the
  // LCD unit.
  gpio_config_t config = {};
  config.pin_bit_mask = EveryPin();
  config.mode = GPIO_MODE_OUTPUT;
  (void)ConfigurePinsAgain(config);
  heldLow_ = true;
}

bool S3PanelBus::Start(std::uint32_t clockHz, InterruptCore core) noexcept {
  if (heldLow_) {
    Stop();
  }
  if (!Reclaim()) {
    return false;
  }
  if (io_ != nullptr) {
    return true;
  }
  // The gate driver starts a frame if its start line is low, so keep that line
  // high between frames.
  gpio_config_t lines = {};
  lines.pin_bit_mask = PinMask(pins_.latch) | PinMask(pins_.gateClock) | PinMask(pins_.gateStart);
  lines.mode = GPIO_MODE_OUTPUT;
  gpio_set_level(pins_.latch, 0);
  gpio_set_level(pins_.gateClock, 0);
  gpio_set_level(pins_.gateStart, 1);
  if (ConfigurePinsAgain(lines) != ESP_OK) {
    Stop();
    return false;
  }
  // Make the bus's own pins plain outputs before the bus claims them. Since
  // ESP-IDF 5.4, the bus does not set their direction, so a pin that is
  // open-drain after a reset would stay open-drain (M5GFX found this with this
  // panel).
  gpio_config_t own = {};
  own.pin_bit_mask = PinMask(pins_.sourceClock) | PinMask(pins_.dataOrCommand);
  for (const gpio_num_t pin : pins_.data) {
    own.pin_bit_mask |= PinMask(pin);
    gpio_set_level(pin, 0);
  }
  own.mode = GPIO_MODE_OUTPUT;
  gpio_set_level(pins_.sourceClock, 0);
  gpio_set_level(pins_.dataOrCommand, 1);
  if (ConfigurePinsAgain(own) != ESP_OK) {
    Stop();
    return false;
  }

  bool made = false;
  if (core == InterruptCore::kOther) {
    otherCore_ = xPortGetCoreID() == 0 ? 1 : 0;
    made = RunOnCore(otherCore_, [this, clockHz] { return MakeBus(clockHz); });
  } else {
    otherCore_ = -1;
    made = MakeBus(clockHz);
  }
  if (!made) {
    Stop();
    return false;
  }
  sent_ = 0;
  shifted_.store(0, std::memory_order_relaxed);
  lateShifts_ = 0;
  refusedShifts_ = 0;
  return true;
}

// Creates the bus. Its interrupt runs on the core that calls this function.
bool S3PanelBus::MakeBus(std::uint32_t clockHz) noexcept {
  esp_lcd_i80_bus_config_t bus = {};
  bus.dc_gpio_num = pins_.dataOrCommand;
  bus.wr_gpio_num = pins_.sourceClock;
  bus.clk_src = LCD_CLK_SRC_DEFAULT;
  for (std::size_t line = 0; line < pins_.data.size(); ++line) {
    bus.data_gpio_nums[line] = pins_.data[line];
  }
  bus.bus_width = pins_.data.size();
  bus.max_transfer_bytes = shape_.SentBytes();
  bus.dma_burst_size = 32;
  if (esp_lcd_new_i80_bus(&bus, &bus_) != ESP_OK) {
    bus_ = nullptr;
    return false;
  }

  esp_lcd_panel_io_i80_config_t io = {};
  io.cs_gpio_num = pins_.sourceStart;  // Low while a row goes out.
  io.pclk_hz = clockHz;
  io.trans_queue_depth = kMostOutstanding;
  io.on_color_trans_done = &S3PanelBus::OnShifted;
  io.user_ctx = this;
  io.lcd_cmd_bits = 0;  // Data only, with no command before it.
  io.lcd_param_bits = 0;
  io.dc_levels.dc_idle_level = 1;
  io.dc_levels.dc_cmd_level = 1;
  io.dc_levels.dc_dummy_level = 1;
  io.dc_levels.dc_data_level = 1;
  // The clock idles low, and each byte is clocked in on its rising edge.
  io.flags.pclk_idle_low = 1;
  if (esp_lcd_new_panel_io_i80(bus_, &io, &io_) != ESP_OK) {
    io_ = nullptr;
    return false;
  }
  return true;
}

void S3PanelBus::FreeBus() noexcept {
  if (io_ != nullptr) {
    esp_lcd_panel_io_del(io_);
    io_ = nullptr;
  }
  if (bus_ != nullptr) {
    esp_lcd_del_i80_bus(bus_);
    bus_ = nullptr;
  }
}

void S3PanelBus::Stop() noexcept {
  if (io_ != nullptr) {
    // To free the bus, ESP-IDF's driver waits without a limit for every row
    // that it accepted. The panel's voltages are still up, so wait here
    // instead, for a limited time.
    const std::uint64_t began = NowUs();
    while (Outstanding() != 0 && NowUs() - began <= kMostOutstanding * kShiftLimitUs) {
    }
    if (Outstanding() != 0) {
      keptBus.store(this, std::memory_order_release);
      // As inputs, the pins ignore the bus. They must not drive the panel while
      // its supply goes down.
      LetGo();
      return;
    }
  }
  // The core that created the bus has its interrupt, so free the bus there.
  if (otherCore_ >= 0 && (io_ != nullptr || bus_ != nullptr)) {
    (void)RunOnCore(otherCore_, [this] {
      FreeBus();
      return true;
    });
  }
  FreeBus();
  otherCore_ = -1;
  LetGo();
}

bool S3PanelBus::Reclaim() noexcept {
  S3PanelBus* const kept = keptBus.load(std::memory_order_acquire);
  if (kept == nullptr) {
    return true;
  }
  if (kept->Outstanding() != 0) {
    return false;
  }
  keptBus.store(nullptr, std::memory_order_release);
  kept->Stop();
  return true;
}

bool S3PanelBus::OnShifted(esp_lcd_panel_io_handle_t /*io*/, esp_lcd_panel_io_event_data_t* /*data*/,
                           void* self) noexcept {
  auto* bus = static_cast<S3PanelBus*>(self);
  bus->shiftEndedUs_.store(static_cast<std::uint32_t>(esp_timer_get_time()), std::memory_order_relaxed);
  bus->shifted_.fetch_add(1, std::memory_order_release);
  return false;  // This woke no task.
}

void S3PanelBus::Measure(std::uint32_t rowUs, std::uint32_t slackUs) noexcept {
  rowUs_ = rowUs;
  slackUs_ = slackUs;
  times_ = {};
}

void S3PanelBus::SetStart(bool high) noexcept { gpio_set_level(pins_.gateStart, high ? 1 : 0); }

void S3PanelBus::SetGateClock(bool high) noexcept {
  gpio_set_level(pins_.gateClock, high ? 1 : 0);
  const std::uint64_t now = NowUs();
  if (high) {
    gateRoseUs_ = now;
    return;
  }
  const auto heldUs = static_cast<std::uint32_t>(now - gateRoseUs_);
  ++times_.gateHighs;
  times_.longestHighUs = std::max(times_.longestHighUs, heldUs);
  // The time from the rise until the bus reported the end of a transfer. If the
  // report came before the rise, the difference wraps around to a large number,
  // which counts as after the fall.
  const std::uint32_t inAfterRiseUs =
      shiftEndedUs_.load(std::memory_order_relaxed) - static_cast<std::uint32_t>(gateRoseUs_);
  const bool interruptNearFall = inAfterRiseUs + kNearFallUs >= rowUs_ && inAfterRiseUs <= heldUs;
  times_.interruptsNearFall += interruptNearFall ? 1U : 0U;
  if (heldUs > rowUs_ + slackUs_) {
    ++times_.highsOverLimit;
    times_.highsOverWithInterrupt += interruptNearFall ? 1U : 0U;
  }
}

void S3PanelBus::Latch() noexcept {
  gpio_set_level(pins_.latch, 1);
  esp_rom_delay_us(1);
  gpio_set_level(pins_.latch, 0);
}

void S3PanelBus::ShiftRow(std::span<const std::uint8_t> codes) noexcept {
  if (io_ == nullptr || Outstanding() >= kMostOutstanding) {
    ++refusedShifts_;
    return;
  }
  // No command: the bus has no command bits.
  const std::uint64_t began = NowUs();
  shiftBeganUs_ = static_cast<std::uint32_t>(began);
  if (esp_lcd_panel_io_tx_color(io_, -1, codes.data(), codes.size()) == ESP_OK) {
    ++sent_;
  } else {
    ++refusedShifts_;
  }
  times_.longestShiftCallUs = std::max(times_.longestShiftCallUs, static_cast<std::uint32_t>(NowUs() - began));
}

bool S3PanelBus::WaitShifted() noexcept {
  if (Failed()) {
    return false;
  }
  std::uint64_t began = NowUs();
  bool late = false;
  while (Outstanding() != 0) {
    // If the driver has room for the next row, continue the frame without
    // waiting for the late row. The next wait then covers both rows. The gate
    // clock is low during this wait, so the panel drives no row.
    if (late && Outstanding() < kMostOutstanding) {
      return true;
    }
    if (NowUs() - began > kShiftLimitUs) {
      // Count each further kShiftLimitUs too, so that a row that never finishes
      // ends the frame.
      ++lateShifts_;
      if (Failed()) {
        return false;
      }
      late = true;
      began = NowUs();
    }
  }
  const std::uint32_t tookUs = shiftEndedUs_.load(std::memory_order_relaxed) - shiftBeganUs_;
  times_.longestShiftUs = std::max(times_.longestShiftUs, tookUs);
  ++times_.shifts;
  times_.shiftsUs += tookUs;
  return true;
}

std::uint64_t S3PanelBus::NowUs() noexcept { return static_cast<std::uint64_t>(esp_timer_get_time()); }

void S3PanelBus::WaitUntil(std::uint64_t us) noexcept {
  // Read the clock that measures a row's time. The accuracy of a delay that
  // counts the processor's cycles would depend on that count.
  while (NowUs() < us) {
  }
}

}  // namespace bn::hw
