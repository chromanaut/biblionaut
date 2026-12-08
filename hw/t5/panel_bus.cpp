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

// A row of 248 bytes takes 15.5 us at 16 MHz. A row that is not in after
// this long is late, and the code stops waiting for it.
constexpr std::uint64_t kShiftLimitUs = 1'000;

// An interrupt from the bus counts as near the gate clock's fall from this
// long before the end of a row's time.
constexpr std::uint32_t kNearFallUs = 10;

// The stack of the task that creates or frees the bus on the other core.
constexpr std::uint32_t kHelperStackBytes = 4096;

constexpr std::uint64_t PinMask(gpio_num_t pin) noexcept {
  return 1ULL << static_cast<unsigned>(std::to_underlying(pin));
}

// Runs `work` in a new task on core `core` and waits for it to end, so that
// any interrupt that `work` sets up belongs to that core. The task returns
// the result through the waiter's task notification, which orders it.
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

// Sets every pin of the panel's lines to an input with no pull.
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
  // Sets the lines that the processor drives to their resting levels: the
  // latch and the gate clock low, and the gate driver's start high (the
  // gate driver starts on low).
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
  // Makes the bus's own pins ordinary outputs, low, before the bus claims
  // them: from ESP-IDF 5.4 the bus no longer sets their direction, and a
  // pin left open-drain from start-up would stay open-drain (M5GFX found
  // this with this panel).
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

// Creates the bus and its device on whichever core this runs on; the bus's
// interrupt then runs on that core.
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
  // Frees the bus on the core that created it, which owns its interrupt.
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
  // The time from the rise until the bus reported the last row in. For a
  // row that went in before the rise, the difference wraps around to a
  // large number, which lies past the fall.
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
  // Spins on the same clock that measures a row's time: a delay counted in
  // the processor's cycles is only as exact as its count.
  while (NowUs() < us) {
  }
}

}  // namespace bn::hw
