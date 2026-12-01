#include "core/input.h"

#include <driver/gpio.h>
#include <esp_err.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

#include "core/metrics.h"
#include "core/trace.h"
#include "esp32/loop.h"
#include "hw/platform.h"
#include "hw/trace_ids.h"
#include "t5/board.h"

// The T5's two buttons that the firmware can read: BOOT, on GPIO0, and the
// user key, on the expander's IO1_2, each low while it is down. Until the
// device has a way of turning pages of its own, BOOT stands for Down and the
// key for Up. Its reset button and its power key are not the firmware's to
// read.
//
// Neither can raise an interrupt the way the firmware reads it, so both are
// read every few milliseconds by a timer, as the X4's are (xteink/input.cpp):
// BOOT from its pin, the key over I2C, which takes about a tenth of a
// millisecond. What the readings show is queued as events.

namespace bn::hw {

namespace {

constexpr gpio_num_t kPinBoot = GPIO_NUM_0;
constexpr std::uint8_t kKeyBit = 0x04;  // In the expander's input port 1.

constexpr core::Button kBootButton = core::Button::kDown;
constexpr core::Button kKeyButton = core::Button::kUp;

// How often the buttons are read: two readings have to agree.
constexpr std::uint64_t kReadPeriodUs = 5'000;

// Events waiting to be collected. A press and its release are two.
constexpr UBaseType_t kQueueLength = 16;

// Events lost because nothing collected them in time.
core::Counter inputDropped{"input_dropped"};

class T5Input final : public core::Input {
 public:
  [[nodiscard]] bool Start() noexcept override {
    if (started_) {
      return true;
    }
    if (!IsT5()) {
      return false;  // On another board GPIO0 and the expander are not these.
    }
    gpio_config_t boot = {};
    boot.pin_bit_mask = 1ULL << static_cast<unsigned>(kPinBoot);
    boot.mode = GPIO_MODE_INPUT;
    boot.pull_up_en = GPIO_PULLUP_ENABLE;
    gpio_config(&boot);

    if (queue_ == nullptr) {
      queue_ = xQueueCreateStatic(kQueueLength, sizeof(core::InputEvent), queueStorage_.data(), &queueControl_);
    }
    esp_timer_create_args_t timer = {};
    timer.callback = &OnTimer;
    timer.arg = this;
    timer.dispatch_method = ESP_TIMER_TASK;
    timer.name = "buttons";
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
  static void OnTimer(void* self) noexcept { static_cast<T5Input*>(self)->Read(); }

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

    core::ButtonSet reading = 0;
    if (gpio_get_level(kPinBoot) == 0) {
      reading |= core::ButtonBit(kBootButton);
    }
    // A reading of the key that fails counts as up; one alone changes
    // nothing, since two must agree.
    std::uint8_t keys = 0xFF;
    if (ReadT5Keys(keys) && (keys & kKeyBit) == 0) {
      reading |= core::ButtonBit(kKeyButton);
    }

    const bool wasSettled = sampler_.Settled();
    const core::InputSampler::Events events = sampler_.Sample(reading, now);
    bool changed = false;
    for (const core::InputEvent& event : events) {
      changed = changed || event.kind != core::InputEventKind::kHold;
      if (event.kind == core::InputEventKind::kPress) {
        BN_TRACE_TOP_SPAN_SINCE(kSpanButtonPress, static_cast<std::uint32_t>(event.timeUs),
                                static_cast<std::uint32_t>(event.button));
      } else if (event.kind == core::InputEventKind::kRelease) {
        BN_TRACE_TOP_SPAN_SINCE(kSpanButtonRelease, static_cast<std::uint32_t>(event.timeUs),
                                static_cast<std::uint32_t>(event.button));
      }
      if (xQueueSend(queue_, &event, 0) != pdTRUE) {
        inputDropped.Add();
      }
    }
    if (events.count != 0) {
      WakeLoop();  // It has something to act on.
    }
    if (!wasSettled && sampler_.Settled() && !changed) {
      unsettled_.fetch_add(1, std::memory_order_relaxed);
    }
  }

  esp_timer_handle_t timer_ = nullptr;
  QueueHandle_t queue_ = nullptr;
  StaticQueue_t queueControl_ = {};
  std::array<std::uint8_t, kQueueLength * sizeof(core::InputEvent)> queueStorage_{};
  core::InputSampler sampler_;
  // Kept by the timer's task, and read from the application's.
  std::uint64_t lastReadUs_ = 0;
  std::atomic<std::uint32_t> readings_{0};
  std::atomic<std::uint32_t> unsettled_{0};
  std::atomic<std::uint32_t> longestGapUs_{0};
  bool started_ = false;
};

}  // namespace

core::Input& SystemInput() noexcept {
  static T5Input instance;
  return instance;
}

}  // namespace bn::hw
