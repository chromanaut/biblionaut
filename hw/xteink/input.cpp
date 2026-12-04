#include "core/input.h"

#include <driver/gpio.h>
#include <esp_adc/adc_oneshot.h>
#include <esp_err.h>
#include <esp_sleep.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <sdkconfig.h>

#include <array>
#include <atomic>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <utility>

#include "core/metrics.h"
#include "core/trace.h"
#include "esp32/loop.h"
#include "hw/platform.h"
#include "hw/trace_ids.h"
#include "xteink/adc.h"

// The Xteink X4's buttons, and the X3's, which are wired alike.
//
// Six of the seven share two analogue pins. Each button connects its pin to
// a different point on a chain of resistors, so which button is down is read
// as a voltage; nothing down reads as the full voltage. Only the power
// button has a pin of its own. A voltage cannot raise an interrupt, so the
// pins are read every few milliseconds by a timer, which runs whatever the
// rest of the firmware is doing, and what the readings show is queued as
// events.
//
// A chip that sleeps when the application is idle is not woken by that
// timer: the pins are then read once each time something else wakes it,
// which the application's loop does every few tens of milliseconds. A
// reading that shows a change keeps the chip awake, so that the readings
// after it come at the timer's rate and a press is believed as soon as it
// would have been; and so does a button that is down, until it is let go.
// The Power button wakes the chip by itself.
//
// The pins and the voltage levels follow the OpenX4 community SDK (see
// THIRD_PARTY.md), which measured them on real devices.

namespace bn::hw {

namespace {

constexpr adc_channel_t kFrontButtons = ADC_CHANNEL_1;  // GPIO 1: Back, Confirm, Left, Right.
constexpr adc_channel_t kSideButtons = ADC_CHANNEL_2;   // GPIO 2: Up, Down.
constexpr gpio_num_t kPinPower = GPIO_NUM_3;            // Low while the button is down.

// How often the buttons are read. With two readings needed to agree, a
// press is known 5 ms after it is first seen, and is dated from then.
constexpr std::uint64_t kReadPeriodUs = 5'000;

// Events waiting to be collected. A press and its release are two.
constexpr UBaseType_t kQueueLength = 16;

// A reading above this (of 4095) means no button on the pin is down.
constexpr int kNothingDown = 3900;

// One step of a pin's chain: readings above `above`, and below the step
// before, are this button.
struct Level {
  int above;
  core::Button button;
};

// Readings measured with each button down, on an X4: Back about 3510,
// Confirm 2690, Left 1490, Right 5; Up about 2240, Down 5. On an X3: Back
// 3565, Confirm 2722, Left 1484 to 1492, Right 0; Up 2267 to 2269, Down 4
// to 5. The boundaries are half-way between the X4's neighbours, and every
// X3 reading falls where they put it.
constexpr std::array<Level, 4> kFrontLevels = {{
    {3100, core::Button::kBack},
    {2090, core::Button::kConfirm},
    {750, core::Button::kLeft},
    {INT_MIN, core::Button::kRight},
}};
constexpr std::array<Level, 2> kSideLevels = {{
    {1120, core::Button::kUp},
    {INT_MIN, core::Button::kDown},
}};

// Events lost because nothing collected them in time.
core::Counter inputDropped{"input_dropped"};

template <std::size_t Count>
core::ButtonSet ButtonAt(int reading, const std::array<Level, Count>& levels) noexcept {
  if (reading > kNothingDown) {
    return 0;
  }
  for (const Level& level : levels) {
    if (reading > level.above) {
      return core::ButtonBit(level.button);
    }
  }
  return 0;
}

class XteinkInput final : public core::Input {
 public:
  [[nodiscard]] bool Start() noexcept override {
    if (started_) {
      return true;
    }
    adc_ = XteinkAdc();
    if (adc_ == nullptr || !XteinkAdcUse(kFrontButtons) || !XteinkAdcUse(kSideButtons)) {
      return false;
    }

    gpio_config_t power = {};
    power.pin_bit_mask = 1ULL << unsigned{std::to_underlying(kPinPower)};
    power.mode = GPIO_MODE_INPUT;
    power.pull_up_en = GPIO_PULLUP_ENABLE;
    gpio_config(&power);
#if CONFIG_PM_ENABLE
    // Asleep, the chip is woken by this pin going low. If that cannot be
    // arranged, the button is found down at the next reading, as the
    // others are.
    if (gpio_wakeup_enable(kPinPower, GPIO_INTR_LOW_LEVEL) == ESP_OK) {
      (void)esp_sleep_enable_gpio_wakeup();
    }
#endif

    if (queue_ == nullptr) {
      queue_ = xQueueCreateStatic(kQueueLength, sizeof(core::InputEvent), queueStorage_.data(), &queueControl_);
    }
    esp_timer_create_args_t timer = {};
    timer.callback = &OnTimer;
    timer.arg = this;
    timer.dispatch_method = ESP_TIMER_TASK;
    timer.name = "buttons";
    // If the chip was asleep through several periods, one reading on waking
    // is enough.
    timer.skip_unhandled_events = true;
    if (queue_ == nullptr || (timer_ == nullptr && esp_timer_create(&timer, &timer_) != ESP_OK) ||
        esp_timer_start_periodic(timer_, kReadPeriodUs) != ESP_OK) {
      return false;
    }
    started_ = true;
    return true;
  }

  [[nodiscard]] bool Next(core::InputEvent& event) noexcept override {
    return queue_ != nullptr && xQueueReceive(queue_, &event, 0) == pdTRUE;
  }

  [[nodiscard]] core::InputStats Stats() noexcept override {
    return {.readings = readings_.load(std::memory_order_relaxed),
            .unsettled = unsettled_.load(std::memory_order_relaxed),
            .longestGapUs = longestGapUs_.exchange(0, std::memory_order_relaxed)};
  }

 private:
  static void OnTimer(void* self) noexcept { static_cast<XteinkInput*>(self)->Read(); }

  // In the timer's task, every kReadPeriodUs.
  void Read() noexcept {
    const auto now = static_cast<std::uint64_t>(esp_timer_get_time());
    if (lastReadUs_ != 0) {
      const auto gap = static_cast<std::uint32_t>(now - lastReadUs_);
      if (gap > longestGapUs_.load(std::memory_order_relaxed)) {
        longestGapUs_.store(gap, std::memory_order_relaxed);
      }
    }
    lastReadUs_ = now;
    readings_.fetch_add(1, std::memory_order_relaxed);

    core::ButtonSet reading = ReadPin(kFrontButtons, kFrontLevels) | ReadPin(kSideButtons, kSideLevels);
    if (gpio_get_level(kPinPower) == 0) {
      reading |= core::ButtonBit(core::Button::kPower);
    }

    const bool wasSettled = sampler_.Settled();
    const core::InputSampler::Events events = sampler_.Sample(reading, now);
    bool changed = false;
    for (const core::InputEvent& event : events) {
      changed = changed || event.kind != core::InputEventKind::kHold;
      // From the reading that first showed the change to this one, which
      // settled it. Trace times are the low half of the same clock.
      if (event.kind == core::InputEventKind::kPress) {
        BN_TRACE_TOP_SPAN_SINCE(kSpanButtonPress, static_cast<std::uint32_t>(event.timeUs),
                                std::uint32_t{std::to_underlying(event.button)});
      } else if (event.kind == core::InputEventKind::kRelease) {
        BN_TRACE_TOP_SPAN_SINCE(kSpanButtonRelease, static_cast<std::uint32_t>(event.timeUs),
                                std::uint32_t{std::to_underlying(event.button)});
      }
      if (xQueueSend(queue_, &event, 0) != pdTRUE) {
        inputDropped.Add();
      }
    }
    if (events.count != 0) {
      WakeLoop();  // It has something to act on.
    }
    if (!wasSettled && sampler_.Settled() && !changed) {
      // A reading showed a change, and the readings after it took it back.
      unsettled_.fetch_add(1, std::memory_order_relaxed);
    }
    // Something is going on with the buttons: the chip stays awake for
    // the readings that will say what.
    if (!sampler_.Settled() || sampler_.Down() != 0) {
      watching_.Hold();
    } else {
      watching_.Release();
    }
  }

  // Which button on one pin is down. A reading that fails counts as none;
  // one such reading alone changes nothing, since two must agree.
  template <std::size_t Count>
  core::ButtonSet ReadPin(adc_channel_t pin, const std::array<Level, Count>& levels) noexcept {
    int reading = 0;
    if (adc_oneshot_read(adc_, pin, &reading) != ESP_OK) {
      return 0;
    }
    return ButtonAt(reading, levels);
  }

  adc_oneshot_unit_handle_t adc_ = nullptr;
  esp_timer_handle_t timer_ = nullptr;
  QueueHandle_t queue_ = nullptr;
  StaticQueue_t queueControl_ = {};
  std::array<std::uint8_t, kQueueLength * sizeof(core::InputEvent)> queueStorage_{};
  core::InputSampler sampler_;
  AwakeHold watching_{"buttons"};
  // Kept by the timer's task, and read from the application's.
  std::uint64_t lastReadUs_ = 0;
  std::atomic<std::uint32_t> readings_{0};
  std::atomic<std::uint32_t> unsettled_{0};
  std::atomic<std::uint32_t> longestGapUs_{0};
  bool started_ = false;
};

}  // namespace

core::Input& SystemInput() noexcept {
  static XteinkInput instance;
  return instance;
}

}  // namespace bn::hw
