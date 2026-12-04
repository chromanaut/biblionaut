#include "t5/panel_bus.h"

#include <driver/gpio.h>
#include <esp_err.h>
#include <esp_lcd_io_i80.h>
#include <esp_lcd_panel_io.h>
#include <esp_rom_sys.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <utility>

namespace bn::hw {

namespace {

constexpr std::array<gpio_num_t, 8> kPinsData = {GPIO_NUM_5,  GPIO_NUM_6,  GPIO_NUM_7,  GPIO_NUM_15,
                                                 GPIO_NUM_16, GPIO_NUM_17, GPIO_NUM_18, GPIO_NUM_8};
constexpr gpio_num_t kPinSourceClock = GPIO_NUM_4;   // CKH.
constexpr gpio_num_t kPinSourceStart = GPIO_NUM_41;  // STH.
constexpr gpio_num_t kPinUnused = GPIO_NUM_46;       // The bus's data-or-command line.
constexpr gpio_num_t kPinLatch = GPIO_NUM_42;        // LE.
constexpr gpio_num_t kPinGateClock = GPIO_NUM_48;    // CKV.
constexpr gpio_num_t kPinGateStart = GPIO_NUM_45;    // STV.

// A row of 248 bytes takes 15.5 us at 16 MHz; one that is not in after this
// much is late, and waited for no longer.
constexpr std::uint64_t kShiftLimitUs = 1'000;

// The bus's interrupt is counted near the gate clock's fall from this long
// before the end of a row's time.
constexpr std::uint32_t kNearFallUs = 10;

// The stack of the task that makes or frees the bus on the other core.
constexpr std::uint32_t kHelperStackBytes = 4096;

constexpr std::uint64_t PinMask(gpio_num_t pin) noexcept {
  return 1ULL << static_cast<unsigned>(std::to_underlying(pin));
}

// Runs `work` in a task of its own on core `core` and waits for it to end,
// so that an interrupt it sets up is that core's. The result is handed
// back through the task's notification, which orders it.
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

// Every pin the panel's lines are on, as inputs with no pull.
void LetGo() noexcept {
  gpio_config_t config = {};
  config.pin_bit_mask = PinMask(kPinSourceClock) | PinMask(kPinSourceStart) | PinMask(kPinUnused) | PinMask(kPinLatch) |
                        PinMask(kPinGateClock) | PinMask(kPinGateStart);
  for (const gpio_num_t pin : kPinsData) {
    config.pin_bit_mask |= PinMask(pin);
  }
  config.mode = GPIO_MODE_INPUT;
  config.pull_up_en = GPIO_PULLUP_DISABLE;
  config.pull_down_en = GPIO_PULLDOWN_DISABLE;
  gpio_config(&config);
}

}  // namespace

bool T5PanelBus::Start(std::uint32_t clockHz, InterruptCore core) noexcept {
  if (io_ != nullptr) {
    return true;
  }
  // The lines the processor sets, at rest: the latch and the gate clock
  // low, the gate driver's start high (it starts on low).
  gpio_config_t lines = {};
  lines.pin_bit_mask = PinMask(kPinLatch) | PinMask(kPinGateClock) | PinMask(kPinGateStart);
  lines.mode = GPIO_MODE_OUTPUT;
  gpio_set_level(kPinLatch, 0);
  gpio_set_level(kPinGateClock, 0);
  gpio_set_level(kPinGateStart, 1);
  if (gpio_config(&lines) != ESP_OK) {
    Stop();
    return false;
  }
  // The bus's own pins, made ordinary outputs, low, before the bus has
  // them: from ESP-IDF 5.4 the bus no longer sets their direction, and a
  // pin left open-drain from start-up would stay so (M5GFX found it with
  // this panel).
  gpio_config_t own = {};
  own.pin_bit_mask = PinMask(kPinSourceClock) | PinMask(kPinUnused);
  for (const gpio_num_t pin : kPinsData) {
    own.pin_bit_mask |= PinMask(pin);
    gpio_set_level(pin, 0);
  }
  own.mode = GPIO_MODE_OUTPUT;
  gpio_set_level(kPinSourceClock, 0);
  gpio_set_level(kPinUnused, 1);
  if (gpio_config(&own) != ESP_OK) {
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
  return true;
}

// The bus and its device, on whichever core this runs on, which is the one
// its interrupt then runs on.
bool T5PanelBus::MakeBus(std::uint32_t clockHz) noexcept {
  esp_lcd_i80_bus_config_t bus = {};
  bus.dc_gpio_num = kPinUnused;
  bus.wr_gpio_num = kPinSourceClock;
  bus.clk_src = LCD_CLK_SRC_DEFAULT;
  for (std::size_t line = 0; line < kPinsData.size(); ++line) {
    bus.data_gpio_nums[line] = kPinsData[line];
  }
  bus.bus_width = kPinsData.size();
  bus.max_transfer_bytes = kSentBytes;
  bus.dma_burst_size = 32;
  if (esp_lcd_new_i80_bus(&bus, &bus_) != ESP_OK) {
    bus_ = nullptr;
    return false;
  }

  esp_lcd_panel_io_i80_config_t io = {};
  io.cs_gpio_num = kPinSourceStart;  // Low while a row goes out.
  io.pclk_hz = clockHz;
  io.trans_queue_depth = 2;
  io.on_color_trans_done = &T5PanelBus::OnShifted;
  io.user_ctx = this;
  io.lcd_cmd_bits = 0;  // Data alone: no command before it.
  io.lcd_param_bits = 0;
  io.dc_levels.dc_idle_level = 1;
  io.dc_levels.dc_cmd_level = 1;
  io.dc_levels.dc_dummy_level = 1;
  io.dc_levels.dc_data_level = 1;
  // The clock at rest low, each byte taken on its rising edge.
  io.flags.pclk_idle_low = 1;
  if (esp_lcd_new_panel_io_i80(bus_, &io, &io_) != ESP_OK) {
    io_ = nullptr;
    return false;
  }
  return true;
}

void T5PanelBus::FreeBus() noexcept {
  if (io_ != nullptr) {
    esp_lcd_panel_io_del(io_);
    io_ = nullptr;
  }
  if (bus_ != nullptr) {
    esp_lcd_del_i80_bus(bus_);
    bus_ = nullptr;
  }
}

void T5PanelBus::Stop() noexcept {
  // Freed on the core it was made on, whose interrupt it is.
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

bool T5PanelBus::OnShifted(esp_lcd_panel_io_handle_t /*io*/, esp_lcd_panel_io_event_data_t* /*data*/,
                           void* self) noexcept {
  auto* bus = static_cast<T5PanelBus*>(self);
  bus->shiftEndedUs_.store(static_cast<std::uint32_t>(esp_timer_get_time()), std::memory_order_relaxed);
  bus->shifted_.fetch_add(1, std::memory_order_release);
  return false;  // No task woken.
}

void T5PanelBus::Measure(std::uint32_t rowUs, std::uint32_t slackUs) noexcept {
  rowUs_ = rowUs;
  slackUs_ = slackUs;
  times_ = {};
}

void T5PanelBus::SetStart(bool high) noexcept { gpio_set_level(kPinGateStart, high ? 1 : 0); }

void T5PanelBus::SetGateClock(bool high) noexcept {
  gpio_set_level(kPinGateClock, high ? 1 : 0);
  const std::uint64_t now = NowUs();
  if (high) {
    gateRoseUs_ = now;
    return;
  }
  const auto heldUs = static_cast<std::uint32_t>(now - gateRoseUs_);
  ++times_.gateHighs;
  times_.longestHighUs = std::max(times_.longestHighUs, heldUs);
  // When the bus said the last row was in, from the rise: past the fall
  // (a row from before the rise) wraps round to a large number.
  const std::uint32_t inAfterRiseUs =
      shiftEndedUs_.load(std::memory_order_relaxed) - static_cast<std::uint32_t>(gateRoseUs_);
  const bool interruptNearFall = inAfterRiseUs + kNearFallUs >= rowUs_ && inAfterRiseUs <= heldUs;
  times_.interruptsNearFall += interruptNearFall ? 1U : 0U;
  if (heldUs > rowUs_ + slackUs_) {
    ++times_.highsOverLimit;
    times_.highsOverWithInterrupt += interruptNearFall ? 1U : 0U;
  }
}

void T5PanelBus::Latch() noexcept {
  gpio_set_level(kPinLatch, 1);
  esp_rom_delay_us(1);
  gpio_set_level(kPinLatch, 0);
}

void T5PanelBus::ShiftRow(std::span<const std::uint8_t> codes) noexcept {
  if (io_ == nullptr) {
    return;
  }
  // No command: the bus has no command bits.
  const std::uint64_t began = NowUs();
  shiftBeganUs_ = static_cast<std::uint32_t>(began);
  if (esp_lcd_panel_io_tx_color(io_, -1, codes.data(), codes.size()) == ESP_OK) {
    ++sent_;
  }
  times_.longestShiftCallUs = std::max(times_.longestShiftCallUs, static_cast<std::uint32_t>(NowUs() - began));
}

void T5PanelBus::WaitShifted() noexcept {
  const std::uint64_t began = NowUs();
  while (shifted_.load(std::memory_order_acquire) != sent_) {
    if (NowUs() - began > kShiftLimitUs) {
      ++lateShifts_;
      shifted_.store(sent_, std::memory_order_relaxed);
      return;
    }
  }
  const std::uint32_t tookUs = shiftEndedUs_.load(std::memory_order_relaxed) - shiftBeganUs_;
  times_.longestShiftUs = std::max(times_.longestShiftUs, tookUs);
  ++times_.shifts;
  times_.shiftsUs += tookUs;
}

std::uint64_t T5PanelBus::NowUs() noexcept { return static_cast<std::uint64_t>(esp_timer_get_time()); }

void T5PanelBus::WaitUntil(std::uint64_t us) noexcept {
  // Spun on the clock itself, which a row's time is measured by: a delay
  // counted in the processor's cycles is only as exact as its count.
  while (NowUs() < us) {
  }
}

}  // namespace bn::hw
