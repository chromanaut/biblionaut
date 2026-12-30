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

// A row of the ED047TC1, 248 bytes, takes 15.5 us at 16 MHz, and one of the
// E0470A14-AF, 314 bytes, takes 15.7 us at 20 MHz. A row that is not in
// after this long is late, and the code stops waiting for it.
constexpr std::uint64_t kShiftLimitUs = 1'000;

// The rows that the bus's driver holds at once: one going out and one behind
// it. Given another while both are outstanding, it waits without a limit.
constexpr std::uint32_t kMostOutstanding = 2;

// An interrupt from the bus counts as near the gate clock's fall from this
// long before the end of a row's time.
constexpr std::uint32_t kNearFallUs = 10;

// The stack of the task that creates or frees the bus on the other core.
constexpr std::uint32_t kHelperStackBytes = 4096;

// The one whose Stop() could not free the LCD unit's bus, or none. Atomic,
// because the task that measures VCOM may leave it to the refresh task.
std::atomic<S3PanelBus*> keptBus{nullptr};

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

}  // namespace

std::uint64_t S3PanelBus::EveryPin() const noexcept {
  std::uint64_t mask = PinMask(pins_.sourceClock) | PinMask(pins_.sourceStart) | PinMask(pins_.dataOrCommand) |
                       PinMask(pins_.latch) | PinMask(pins_.gateClock) | PinMask(pins_.gateStart);
  for (const gpio_num_t pin : pins_.data) {
    mask |= PinMask(pin);
  }
  return mask;
}

// Sets every pin of the panel's lines to an input with no pull.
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
  // The gate clock and the latch first: while both are low, no row is driven
  // and no code is taken over, whatever the other lines do.
  for (const gpio_num_t pin :
       {pins_.gateClock, pins_.latch, pins_.sourceClock, pins_.sourceStart, pins_.dataOrCommand, pins_.gateStart}) {
    gpio_set_level(pin, 0);
  }
  for (const gpio_num_t pin : pins_.data) {
    gpio_set_level(pin, 0);
  }
  // Takes the bus's own pins from the LCD unit: as plain outputs they have the
  // levels just set.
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
  // Sets the lines that the processor drives to their resting levels: the
  // latch and the gate clock low, and the gate driver's start high (the
  // gate driver starts on low).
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
  // Makes the bus's own pins ordinary outputs, low, before the bus claims
  // them: from ESP-IDF 5.4 the bus no longer sets their direction, and a
  // pin left open-drain from start-up would stay open-drain (M5GFX found
  // this with this panel).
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

// Creates the bus and its device on whichever core this runs on; the bus's
// interrupt then runs on that core.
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
    // The driver frees the bus only once every row it accepted is in, and
    // waits for that without a limit. The panel's voltages are still up, so
    // this waits for as long as those rows may take, and then goes on.
    const std::uint64_t began = NowUs();
    while (Outstanding() != 0 && NowUs() - began <= kMostOutstanding * kShiftLimitUs) {
    }
    if (Outstanding() != 0) {
      keptBus.store(this, std::memory_order_release);
      // As inputs, the pins no longer follow the bus, whatever it does. They
      // must not drive the panel while its supply goes down.
      LetGo();
      return;
    }
  }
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
  return false;  // No task woken.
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
    // The frame goes on without a late row, which may still come in: the
    // next wait is for it as well. But the frame goes on only once the driver
    // has room for the next row. The gate clock is low during this wait, so
    // no row is driven, and it is high when the next row is sent.
    if (late && Outstanding() < kMostOutstanding) {
      return true;
    }
    if (NowUs() - began > kShiftLimitUs) {
      // Counts each further kShiftLimitUs as well, so that a row that never
      // comes in ends the frame.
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
  // Spins on the same clock that measures a row's time: a delay counted in
  // the processor's cycles is only as exact as its count.
  while (NowUs() < us) {
  }
}

}  // namespace bn::hw
