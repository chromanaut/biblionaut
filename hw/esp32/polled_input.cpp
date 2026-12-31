#include "esp32/polled_input.h"

#include <esp_err.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>

#include <atomic>
#include <cstdint>
#include <optional>
#include <utility>

#include "core/input.h"
#include "core/metrics.h"
#include "core/trace.h"
#include "esp32/loop.h"
#include "hw/trace_ids.h"

namespace bn::hw {

namespace {

// Events lost because nothing collected them in time.
core::Counter inputDropped{"input_dropped"};

}  // namespace

bool PolledInput::StartReading(const char* name) noexcept {
  if (queue_ == nullptr) {
    queue_ = xQueueCreateStatic(kQueueLength, sizeof(core::InputEvent), queueStorage_.data(), &queueControl_);
  }
  esp_timer_create_args_t timer = {};
  timer.callback = &OnTimer;
  timer.arg = this;
  timer.dispatch_method = ESP_TIMER_TASK;
  timer.name = name;
  // If the chip slept through several periods, one reading on waking is
  // enough.
  timer.skip_unhandled_events = true;
  if (queue_ == nullptr || (timer_ == nullptr && esp_timer_create(&timer, &timer_) != ESP_OK) ||
      esp_timer_start_periodic(timer_, kReadPeriodUs) != ESP_OK) {
    return false;
  }
  started_ = true;
  return true;
}

void PolledInput::StopReading() noexcept {
  // Returns at once unless the timer's task is in this timer's callback, and
  // then waits for the callback to return.
  (void)esp_timer_stop_blocking(timer_, portMAX_DELAY);
  started_ = false;
  lastReadUs_ = 0;
}

bool PolledInput::Pending() const noexcept {
  return queue_ != nullptr && uxQueueSpacesAvailable(queue_) < kQueueLength;
}

bool PolledInput::Next(core::InputEvent& event) noexcept {
  return queue_ != nullptr && xQueueReceive(queue_, &event, 0) == pdTRUE;
}

core::InputStats PolledInput::Stats() noexcept {
  return {.readings = readings_.load(std::memory_order_relaxed),
          .unsettled = unsettled_.load(std::memory_order_relaxed),
          .longestGapUs = longestGapUs_.exchange(0, std::memory_order_relaxed)};
}

void PolledInput::OnTimer(void* self) noexcept {
  auto* input = static_cast<PolledInput*>(self);
  const auto now = static_cast<std::uint64_t>(esp_timer_get_time());
  if (input->lastReadUs_ != 0) {
    const auto gap = static_cast<std::uint32_t>(now - input->lastReadUs_);
    if (gap > input->longestGapUs_.load(std::memory_order_relaxed)) {
      input->longestGapUs_.store(gap, std::memory_order_relaxed);
    }
  }
  input->lastReadUs_ = now;
  input->readings_.fetch_add(1, std::memory_order_relaxed);
  input->Read(now);
}

void PolledInput::SampleButtons(core::ButtonSet reading, std::uint64_t nowUs) noexcept {
  const bool wasSettled = sampler_.Settled();
  const core::InputSampler::Events events = sampler_.Sample(reading, nowUs);
  bool changed = false;
  for (const core::InputEvent& event : events) {
    changed = changed || event.kind != core::InputEventKind::kHold;
    // The span runs from the reading that first showed the change to this
    // one, which settled it. Trace times are the low half of the same
    // clock.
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
    WakeLoop();  // The loop has events to act on.
  }
  if (!wasSettled && sampler_.Settled() && !changed) {
    // A reading showed a change, and the readings after it reversed it.
    unsettled_.fetch_add(1, std::memory_order_relaxed);
  }
}

void PolledInput::QueueFinger(const std::optional<core::InputEvent>& event) noexcept {
  if (!event) {
    return;
  }
  if (event->kind == core::InputEventKind::kTouchMove && uxQueueSpacesAvailable(queue_) < kRoomForMoves) {
    return;
  }
  if (xQueueSend(queue_, &*event, 0) != pdTRUE) {
    inputDropped.Add();
  }
  WakeLoop();  // The loop has an event to act on.
}

}  // namespace bn::hw
